#include "save_manager.hpp"
#include "space_guard.hpp"
#include "zip_util.hpp"
#include "../core/safety_guards.hpp"
#include "../utils/app_paths.hpp"
#include "../utils/log.hpp"
#include "../utils/time_util.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>

namespace Storage {

    bool SaveManager::getActiveAccount(AccountUid& outUid) {
#ifdef __SWITCH__
        // Administrator/System são necessários para accountGetLastOpenedUser e accountListAllUsers em Applet Mode
        Result rc = accountInitialize(AccountServiceType_Administrator);
        if (R_FAILED(rc)) {
            rc = accountInitialize(AccountServiceType_System);
            if (R_FAILED(rc)) {
                rc = accountInitialize(AccountServiceType_Application);
                if (R_FAILED(rc)) return false;
            }
        }
        auto accountGuard = Core::makeScopeGuard([]() {
            accountExit();
        });

        AccountUid uid{};
        rc = accountGetPreselectedUser(&uid);
        if (R_SUCCEEDED(rc) && accountUidIsValid(&uid)) {
            outUid = uid;
            return true;
        }

        rc = accountGetLastOpenedUser(&uid);
        if (R_SUCCEEDED(rc) && accountUidIsValid(&uid)) {
            outUid = uid;
            return true;
        }

        s32 userCount = 0;
        AccountUid uids[8];
        rc = accountListAllUsers(uids, 8, &userCount);
        if (R_SUCCEEDED(rc) && userCount > 0) {
            outUid = uids[0];
            return true;
        }
        return false;
#else
        outUid.uid[0] = 0x0123456789ABCDEFULL;
        outUid.uid[1] = 0xFEDCBA9876543210ULL;
        return true;
#endif
    }

    std::vector<GameSaveInfo> SaveManager::listAvailableSaves(const AccountUid& uid) {
        std::vector<GameSaveInfo> results;
        std::vector<SaveRef> refs;
        if (!saveFileSystem().enumerate(refs)) return results;

        for (const auto& ref : refs) {
            // Save de dispositivo é único no console e vale para qualquer perfil
            if (ref.key.kind == SaveKind::ACCOUNT &&
                (ref.key.uid.uid[0] != uid.uid[0] || ref.key.uid.uid[1] != uid.uid[1])) {
                continue;
            }
            GameSaveInfo info;
            info.titleId = ref.key.titleId;
            info.uid = ref.key.uid;
            info.isDeviceSave = ref.key.kind == SaveKind::DEVICE;
            info.sizeBytes = static_cast<size_t>(ref.sizeBytes);
            ManifestEntry entry;
            if (m_manifest.getEntry(ownerTag(ref.key), ref.key.titleId, entry)) info.lastBackup = entry.lastSyncedModifiedTime;
            results.push_back(info);
        }
        return results;
    }

    LocalSaveStats SaveManager::getLocalSaveStats(const SaveKey& key, const std::atomic<bool>* cancelToken) {
        const std::string cacheKey = ownerTag(key) + "_" + std::to_string(static_cast<unsigned long long>(key.titleId));
        SaveProperties props;
        const bool hasProps = saveFileSystem().readProperties(key, props);
        if (hasProps) {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto it = m_statsCache.find(cacheKey);
            if (it != m_statsCache.end() &&
                it->second.commitId == props.commitId &&
                it->second.commitTime == props.lastCommitTime) {
                return it->second.stats;
            }
        }

        LocalSaveStats stats;
        stats.modifiedTime = hasProps ? props.lastCommitTime : 0;
        {
            ScopedSave mount(key, SaveAccess::READ_ONLY);
            stats.exists = (mount.status() != SaveMountStatus::NOT_FOUND);
            if (!mount.isMounted()) return stats;
            std::vector<std::string> files;
            stats.readable = ZipUtil::listFilesRecursive(mount.root(), "", files);
            stats.empty = stats.readable && files.empty();
            if (stats.readable && !stats.empty) {
                stats.hasCrc = ZipUtil::calculateDirectoryCrc32(mount.root(), stats.crc32, stats.bytes, cancelToken);
            }
        }
        if (hasProps && (stats.hasCrc || stats.empty)) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_statsCache[cacheKey] = CachedStats{props.commitId, props.lastCommitTime, stats};
        }
        return stats;
    }

    namespace {
        // Quanto pode ser gravado em um commit, com folga para os metadados do sistema de arquivos
        uint64_t commitBudget(uint64_t journalBytes) noexcept {
            constexpr uint64_t kMiB = 1024ULL * 1024ULL;
            if (journalBytes == 0U) return kMiB / 2U; // Desconhecido: assume pequeno
            const uint64_t budget = journalBytes > 2U * kMiB ? journalBytes - kMiB : journalBytes / 2U;
            return std::max<uint64_t>(budget, 128ULL * 1024ULL);
        }

        constexpr char kBackupMark[] = "_before_restore_";
        constexpr size_t kMaxLocalBackups = 5;

        std::string titleHex(u64 titleId) {
            char buf[24];
            std::snprintf(buf, sizeof(buf), "%016llX", static_cast<unsigned long long>(titleId));
            return buf;
        }

        // <TID>_<DONO>_before_restore_<ts>.zip, sem nunca reaproveitar um nome existente
        std::string preventiveBackupPath(const SaveKey& key) {
            const std::string prefix = Utils::AppPaths::backups() + "/" + titleHex(key.titleId) + "_" + ownerTag(key) + kBackupMark;
            struct stat st{};
            for (long long ts = static_cast<long long>(Utils::TimeUtil::getNowUtc());; ++ts) {
                std::string path = prefix + std::to_string(ts) + ".zip";
                if (stat(path.c_str(), &st) != 0) return path;
            }
        }

        std::string describeMountFailure(const ScopedSave& mount) {
            char buf[176];
            std::snprintf(buf, sizeof(buf),
                          mount.status() == SaveMountStatus::NOT_FOUND
                              ? "Este perfil não tem save do jogo e não foi possível criá-lo: abra o jogo 1x antes de restaurar (0x%X)."
                              : "Falha ao montar o save (rc=0x%X). Feche o jogo se estiver aberto.",
                          static_cast<unsigned int>(mount.lastError()));
            return buf;
        }

        // Mantém só os backups preventivos mais novos deste save. Nunca apaga o recém-criado (o relógio
        // do console pode estar atrasado) nem os arquivos antigos, que não dizem de quem são.
        void pruneLocalBackups(const SaveKey& key, const std::string& justCreated) {
            size_t kept = justCreated.empty() ? 0U : 1U;
            for (const LocalBackup& b : SaveManager::listLocalBackups(key)) {
                if (!b.ownerKnown || b.path == justCreated || ++kept <= kMaxLocalBackups) continue;
                if (std::remove(b.path.c_str()) == 0) Utils::Logger::logRestore(key.titleId, "Backup preventivo antigo removido: " + b.path);
            }
        }

        // Troca todo o conteúdo do save montado pelo do ZIP e grava com commit
        bool replaceContents(
            ScopedSave& mount,
            std::string_view zipPath,
            const ZipUtil::CommitPlan* plan,
            const std::atomic<bool>* cancelToken,
            std::string& outError
        ) {
            if (!ZipUtil::cleanDirectory(mount.root())) {
                outError = "não foi possível limpar o save";
                return false;
            }
            if (plan && !plan->commit()) {
                outError = "falha ao gravar o save no console";
                return false;
            }
            if (!ZipUtil::unzipToDirectory(zipPath, mount.root(), cancelToken, plan, &outError)) return false;
            if (!mount.commit()) {
                outError = "falha ao gravar o save no console";
                return false;
            }
            return true;
        }
    } // namespace

    std::vector<LocalBackup> SaveManager::listLocalBackups(const SaveKey& key) {
        std::vector<LocalBackup> out;
        const std::string dirPath = Utils::AppPaths::backups();
        DIR* dir = opendir(dirPath.c_str());
        if (!dir) return out;
        auto guard = Core::makeScopeGuard([dir]() { closedir(dir); });

        const std::string own = titleHex(key.titleId) + "_" + ownerTag(key) + kBackupMark;
        const std::string legacy = titleHex(key.titleId) + kBackupMark;
        while (const struct dirent* entry = readdir(dir)) {
            const std::string name = entry->d_name;
            const bool isOwn = name.compare(0U, own.size(), own) == 0;
            if (!isOwn && name.compare(0U, legacy.size(), legacy) != 0) continue;
            const size_t digits = isOwn ? own.size() : legacy.size();
            if (name.size() <= digits + 4U || name.compare(name.size() - 4U, 4U, ".zip") != 0) continue;

            LocalBackup b;
            b.path = dirPath + "/" + name;
            b.createdAt = static_cast<std::time_t>(std::strtoll(name.c_str() + digits, nullptr, 10));
            b.ownerKnown = isOwn;
            struct stat st{};
            if (b.createdAt <= 0 || stat(b.path.c_str(), &st) != 0 || st.st_size <= 0) continue;
            b.sizeBytes = static_cast<size_t>(st.st_size);
            out.push_back(std::move(b));
        }
        std::sort(out.begin(), out.end(), [](const LocalBackup& a, const LocalBackup& b) { return a.createdAt > b.createdAt; });
        return out;
    }

    TransactionalRestoreResult SaveManager::restoreSaveFromZip(
        const SaveKey& requestedKey,
        std::string_view zipPath,
        const std::atomic<bool>* cancelToken,
        const ISpaceProvider* spaceProvider
    ) {
        Core::AutoSleepGuard sleepGuard;
        TransactionalRestoreResult res;
        SaveKey key = requestedKey;
        key.titleId &= ~0x800ULL; // Title ID de atualização -> Title ID base

        auto fail = [&](std::string message) {
            Utils::Logger::logRestore(key.titleId, message);
            res.errorMessage = std::move(message);
            return res;
        };

        // 1. O ZIP inteiro é conferido antes de abrir o save
        std::string err;
        ZipUtil::ZipInfo info;
        if (!ZipUtil::verifyZipIntegrity(zipPath, nullptr, nullptr, &err, cancelToken) || !ZipUtil::inspectZip(zipPath, info, &err)) {
            return fail("Backup inválido, nada foi alterado: " + err);
        }

        // 2. Monta somente o save desta identidade (perfil + jogo), criando-o se não existir
        SaveProperties props;
        const bool hasProps = saveFileSystem().readProperties(key, props);
        ScopedSave mount(key, SaveAccess::READ_WRITE_CREATE);
        if (!mount.isMounted()) return fail(describeMountFailure(mount));
        if (!hasProps) saveFileSystem().readProperties(key, props); // Acabou de ser criado

        const HorizonSpaceProvider defaultSpace;
        if (!preflightRestoreSpaceCheck(zipPath, mount.root(), spaceProvider ? *spaceProvider : defaultSpace, err)) return fail(err);

        // 3. Backup preventivo, relido e comparado com o save antes de prosseguir
        std::vector<std::string> files;
        std::vector<std::string> emptyDirs;
        if (!ZipUtil::listFilesRecursive(mount.root(), "", files, &emptyDirs)) {
            return fail("Não foi possível ler o save atual, nada foi alterado.");
        }
        const bool hadData = !files.empty() || !emptyDirs.empty();
        if (hadData) {
            Utils::AppPaths::ensure();
            const std::string backup = preventiveBackupPath(key);
            uint64_t backupBytes = 0;
            uint64_t backupFiles = 0;
            const uint64_t saveBytes = calculateDirectorySizeBytes(mount.root());
            if (!ZipUtil::zipDirectory(mount.root(), backup, cancelToken, &err) ||
                !ZipUtil::verifyZipIntegrity(backup, &backupBytes, &backupFiles, &err, cancelToken, true) ||
                backupFiles != files.size() || backupBytes != saveBytes) {
                std::remove(backup.c_str());
                return fail("Não foi possível criar o backup preventivo, nada foi alterado. " + err);
            }
            res.backupPath = backup;
            Utils::Logger::logRestore(key.titleId, "Backup preventivo criado: " + backup);
        }

        // 4. Cabe no journal: um commit só, tudo ou nada. Senão: commits parciais, desfeitos pelo backup preventivo
        bool partiallyCommitted = false;
        ZipUtil::CommitPlan plan;
        plan.maxBytes = commitBudget(props.journalBytes);
        plan.commit = [&mount, &partiallyCommitted]() {
            if (!mount.commit()) return false;
            partiallyCommitted = true;
            return true;
        };
        const bool atomic = info.journalBytes <= plan.maxBytes;
        if (replaceContents(mount, zipPath, atomic ? nullptr : &plan, cancelToken, err)) {
            res.success = true;
            res.restoredFilesCount = static_cast<size_t>(info.files);
            pruneLocalBackups(key, res.backupPath);
            Utils::Logger::logRestore(key.titleId, "Restauração concluída. Arquivos gravados: " + std::to_string(info.files));
            return res;
        }

        // 5. Falhou ou foi cancelado: o que não teve commit é descartado pelo sistema
        const std::string cause = "Restauração interrompida (" + err + "). ";
        const bool remounted = mount.discardChanges();
        if (!partiallyCommitted) {
            pruneLocalBackups(key, res.backupPath);
            return fail(cause + "O save original não foi alterado.");
        }

        Utils::Logger::logRestore(key.titleId, cause + "Desfazendo com o backup preventivo...");
        std::string undoErr = "não foi possível reabrir o save";
        const bool undone = remounted && (hadData ? replaceContents(mount, res.backupPath, &plan, nullptr, undoErr)
                                                  : (ZipUtil::cleanDirectory(mount.root()) && mount.commit()));
        if (undone) {
            pruneLocalBackups(key, res.backupPath);
            return fail(cause + "O save original foi recuperado.");
        }

        res.saveDamaged = true;
        return fail(cause + "ATENÇÃO: não foi possível recuperar o save original (" + undoErr + ")." +
                    (hadData ? " Ele está guardado em " + res.backupPath : std::string()));
    }

} // namespace Storage
