#include "sync_engine.hpp"
#include "safety_guards.hpp"
#include "sync_intelligence.hpp"
#include "../storage/zip_util.hpp"
#include "../utils/app_paths.hpp"
#include "../utils/log.hpp"
#include "../utils/time_util.hpp"
#include "../utils/title_resolver.hpp"
#include <algorithm>
#include <cstdio>
#include <sys/stat.h>

namespace Core {

    namespace {
        struct PreparedBackupResult {
            bool skip = false;
            bool allowUpload = false;
            bool blockedBySizeDrop = false;
            std::string statusLog;
            u32 effectiveCrc = 0;
            std::string sha256Hex;
            uint64_t uncompressedBytes = 0;
            uint64_t zipSizeBytes = 0;
        };

        PreparedBackupResult prepareBackupArchive(
            std::string_view saveDir,
            std::string_view tempZipPath,
            bool remoteRootExists,
            const Network::DriveFileInfo* remoteFile,
            bool hasManifestEntry,
            const Storage::ManifestEntry& manifestEntry,
            double maxSizeDropRatio,
            bool forceUpload,
            bool ignoreUnchanged,
            const std::atomic<bool>* cancelToken
        ) {
            PreparedBackupResult out;

            std::string dirSha;
            u32 dirCrc = 0;
            uint64_t dirBytes = 0;
            uint64_t fileCount = 0;
            bool hasDigest = Storage::ZipUtil::calculateDirectoryDigest(
                saveDir,
                dirSha,
                dirCrc,
                dirBytes,
                fileCount,
                cancelToken
            );
            if (!hasDigest && fileCount > 0) {
                // Um arquivo ilegível deixaria o backup incompleto sem ninguém perceber
                out.statusLog = "Não foi possível ler todos os arquivos do save.";
                return out;
            }

            UploadGuardInput guardIn;
            guardIn.localFileCount = fileCount;
            guardIn.localUncompressedBytes = dirBytes;
            guardIn.hasLocalSha256 = hasDigest && !ignoreUnchanged;
            guardIn.localSha256 = dirSha;
            guardIn.remoteRootExists = remoteRootExists;
            guardIn.maxSizeDropRatio = maxSizeDropRatio;
            guardIn.forceUpload = forceUpload;

            if (remoteRootExists && remoteFile && remoteFile->hasAppSha256) {
                guardIn.hasLastValidSha256 = true;
                guardIn.lastValidSha256 = remoteFile->appSha256;
            } else if (hasManifestEntry && manifestEntry.hasSha256) {
                guardIn.hasLastValidSha256 = true;
                guardIn.lastValidSha256 = manifestEntry.lastSyncedSha256;
            }

            if (remoteRootExists && remoteFile && remoteFile->appUncompressedSize > 0) {
                guardIn.lastValidSizeBytes = remoteFile->appUncompressedSize;
            } else if (hasManifestEntry && manifestEntry.lastUncompressedSize > 0) {
                guardIn.lastValidSizeBytes = manifestEntry.lastUncompressedSize;
            }

            UploadGuardResult preCheck = evaluateUploadGuard(guardIn);
            if (preCheck.decision == UploadGuardDecision::SKIP_UNCHANGED_SHA256) {
                out.skip = true;
                out.statusLog = preCheck.reason;
                return out;
            }
            if (preCheck.decision != UploadGuardDecision::ALLOW_UPLOAD) {
                out.blockedBySizeDrop = (preCheck.decision == UploadGuardDecision::BLOCK_SIZE_DROP);
                out.statusLog = preCheck.reason;
                return out;
            }
            if (preCheck.sizeDropWarningForced) {
                out.statusLog = preCheck.reason;
            }

            std::string tempZipStr(tempZipPath);
            bool keepTempZip = false;
            auto tempZipGuard = Core::makeScopeGuard([&]() {
                if (!keepTempZip) {
                    std::remove(tempZipStr.c_str());
                }
            });

            std::string zipErr;
            if (!Storage::ZipUtil::zipDirectory(saveDir, tempZipStr, cancelToken, &zipErr)) {
                out.statusLog = "Falha na compactação do save: " + zipErr;
                return out;
            }

            struct stat zipStat{};
            uint64_t zipSizeBytes = 0;
            if (stat(tempZipStr.c_str(), &zipStat) == 0 && zipStat.st_size > 0) {
                zipSizeBytes = static_cast<uint64_t>(zipStat.st_size);
            }

            uint64_t verifiedBytes = 0;
            uint64_t verifiedFiles = 0;
            bool integrityOk = Storage::ZipUtil::verifyZipIntegrity(
                tempZipStr,
                &verifiedBytes,
                &verifiedFiles,
                &zipErr,
                cancelToken
            );
            if (integrityOk && (verifiedFiles != fileCount || verifiedBytes != dirBytes)) {
                integrityOk = false;
                zipErr = "o pacote não contém todos os arquivos do save";
            }

            guardIn.checkZip = true;
            guardIn.zipIntegrityOk = integrityOk;
            guardIn.zipSizeBytes = zipSizeBytes;
            guardIn.zipErrorDetail = zipErr;

            UploadGuardResult postCheck = evaluateUploadGuard(guardIn);
            if (postCheck.decision != UploadGuardDecision::ALLOW_UPLOAD) {
                out.statusLog = postCheck.reason;
                return out;
            }

            keepTempZip = true;
            out.allowUpload = true;
            out.effectiveCrc = dirCrc;
            out.sha256Hex = std::move(dirSha);
            out.uncompressedBytes = dirBytes;
            out.zipSizeBytes = zipSizeBytes;
            return out;
        }
    } // namespace

    SyncEngine::SyncEngine(Network::DriveClient& client, Storage::SaveManager& saveManager, StateMachine& stateMachine)
        : m_client(client),
          m_saveManager(saveManager),
          m_stateMachine(stateMachine) {
        Storage::SaveManager::getActiveAccount(m_activeUid);
    }

    SyncEngine::~SyncEngine() {
        requestCancel();
        if (m_workerThread.joinable()) m_workerThread.join();
    }

    // ------------------------------------------------------------------ Ciclo de vida

    void SyncEngine::requestCancel() { m_cancelRequested.store(true, std::memory_order_relaxed); }

    std::string SyncEngine::getCurrentGame() {
        std::lock_guard<std::mutex> lock(m_statusMutex);
        return m_currentGame;
    }

    std::string SyncEngine::getStatusDetail() {
        std::lock_guard<std::mutex> lock(m_statusMutex);
        return m_statusDetail;
    }

    OperationSummary SyncEngine::getSummary() {
        std::lock_guard<std::mutex> lock(m_statusMutex);
        return m_summary;
    }

    AccountUid SyncEngine::getActiveUid() const {
        std::lock_guard<std::mutex> lock(m_statusMutex);
        return m_activeUid;
    }

    AccountUid SyncEngine::refreshActiveUid() {
        AccountUid uid = getActiveUid();
        Storage::SaveManager::getActiveAccount(uid);
        std::lock_guard<std::mutex> lock(m_statusMutex);
        m_activeUid = uid;
        return uid;
    }

    void SyncEngine::poll() {
        if (!isRunning() && m_workerThread.joinable()) m_workerThread.join();
    }

    void SyncEngine::setStatus(std::string game, std::string detail) {
        std::lock_guard<std::mutex> lock(m_statusMutex);
        m_currentGame = std::move(game);
        m_statusDetail = std::move(detail);
    }

    void SyncEngine::setDetail(std::string detail) {
        std::lock_guard<std::mutex> lock(m_statusMutex);
        m_statusDetail = std::move(detail);
    }

    void SyncEngine::report(Outcome outcome, std::string message, bool always) {
        std::lock_guard<std::mutex> lock(m_statusMutex);
        if (outcome == Outcome::FAILED && cancelled() && !always) {
            // Interrupção pedida pelo usuário não é uma falha
            m_summary.cancelled = true;
            return;
        }
        ++m_summary.totalProcessed;
        if (outcome == Outcome::DONE) ++m_summary.successCount;
        if (outcome == Outcome::SKIPPED) ++m_summary.skippedCount;
        if ((outcome == Outcome::FAILED && m_summary.failCount++ == 0) ||
            (outcome == Outcome::KEPT && m_summary.keptCount++ == 0 && m_summary.failCount == 0)) {
            m_summary.headline = message;
        }
        m_summary.logMessages.push_back(std::move(message));
    }

    bool SyncEngine::begin(std::string game, std::string detail, std::function<void()> job) {
        if (isRunning()) return false;
        poll();

        m_cancelRequested.store(false, std::memory_order_relaxed);
        m_progress.store(0.0f, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_currentGame = std::move(game);
            m_statusDetail = std::move(detail);
            m_summary = OperationSummary{};
        }
        m_stateMachine.setEngineState(EngineState::PROCESSING);
        m_stateMachine.setScreen(Screen::OPERATION_PROGRESS);

        m_isRunning.store(true, std::memory_order_release);
        m_workerThread = std::thread([this, work = std::move(job)]() {
            {
                AutoSleepGuard sleepGuard;
                Utils::AppPaths::ensure();
                work();
            }
            finish();
        });
        return true;
    }

    void SyncEngine::finish() {
        {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_summary.finished = true;
            m_summary.success = (m_summary.failCount == 0 && !m_summary.cancelled);
            if (m_summary.headline.empty() && !m_summary.logMessages.empty()) m_summary.headline = m_summary.logMessages.back();
            m_stateMachine.setEngineState(m_summary.cancelled ? EngineState::CANCELLED
                                          : m_summary.success ? EngineState::COMPLETED_SUCCESS
                                                              : EngineState::COMPLETED_ERROR);
        }
        m_progress.store(1.0f, std::memory_order_relaxed);
        // Por último: quem vê isRunning() == false já encontra o estado final completo
        m_isRunning.store(false, std::memory_order_release);
    }

    bool SyncEngine::startFullBackup() {
        return begin("Iniciando...", "Procurando saves no console...",
                     [this]() { backupMany({}, true, false); });
    }

    bool SyncEngine::startBackup(std::vector<Storage::SaveKey> keys, bool force) {
        if (keys.empty()) return false;
        const u64 first = keys.front().titleId;
        const bool single = keys.size() == 1U;
        return begin(single ? Utils::TitleResolver::instance().formatTitleForLog(first) : "Iniciando...",
                     "Consultando o Google Drive...",
                     [this, list = std::move(keys), force]() { backupMany(list, false, force); });
    }

    bool SyncEngine::startFullRestore() {
        return begin("Iniciando...", "Consultando o Google Drive...", [this]() { restoreAll(); });
    }

    bool SyncEngine::startSingleRestore(const Storage::SaveKey& target, const Network::DriveFileInfo& file, bool historical) {
        return begin(Utils::TitleResolver::instance().formatTitleForLog(target.titleId),
                     "Baixando save do Google Drive...",
                     [this, target, file, historical]() { restoreOne(target, file, !historical, 0.0f, 1.0f); });
    }

    bool SyncEngine::startLocalRestore(const Storage::SaveKey& target, const std::string& zipPath) {
        return begin(Utils::TitleResolver::instance().formatTitleForLog(target.titleId),
                     "Restaurando backup do cartão SD...",
                     [this, target, zipPath]() { applyRestore(target, zipPath, nullptr); });
    }

    bool SyncEngine::startTestConnection() {
        return begin("Google Drive API", "Validando autenticação e conectividade...", [this]() {
            std::string err;
            if (m_client.testConnection(&err, &m_cancelRequested)) report(Outcome::DONE, "Conexão com Google Drive API bem-sucedida!");
            else report(Outcome::FAILED, "Falha na conexão: " + err);
        });
    }

    // ------------------------------------------------------------------ Backup

    void SyncEngine::backupMany(std::vector<Storage::SaveKey> keys, bool all, bool force) {
        const AccountUid uid = refreshActiveUid();
        if (all) {
            for (const auto& save : m_saveManager.listAvailableSaves(uid)) keys.push_back(save.key());
        }
        if (keys.empty()) {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_summary.logMessages.push_back("Nenhum save encontrado no console.");
            return;
        }

        std::vector<Network::DriveFileInfo> remote;
        std::string err;
        if (!m_client.listDriveSaves(remote, &err, &m_cancelRequested)) {
            report(Outcome::FAILED, "Não foi possível consultar o Google Drive: " + err);
            return;
        }

        const float span = 1.0f / static_cast<float>(keys.size());
        for (size_t i = 0; i < keys.size(); ++i) {
            if (cancelled()) {
                report(Outcome::FAILED, "");
                return;
            }
            const std::string owner = Storage::ownerTag(keys[i]);
            const Network::DriveFileInfo* match = nullptr;
            for (const auto& f : remote) {
                if (f.titleId == keys[i].titleId && f.owner == owner && (!match || f.modifiedTime > match->modifiedTime)) match = &f;
            }
            const float from = static_cast<float>(i) * span;
            m_progress.store(from, std::memory_order_relaxed);
            backupOne(keys[i], match, force || m_client.isForceUploadEnabled(), from, span);
        }
    }

    void SyncEngine::backupOne(const Storage::SaveKey& key, const Network::DriveFileInfo* remote, bool force, float from, float span) {
        const std::string label = Utils::TitleResolver::instance().formatTitleForLog(key.titleId);
        const std::string owner = Storage::ownerTag(key);
        setStatus(label, "Calculando SHA-256 e integridade do save...");

        Storage::SyncManifest& manifest = m_saveManager.manifest();
        Storage::ManifestEntry entry;
        const bool hasEntry = manifest.getEntry(owner, key.titleId, entry);
        // Histórico pendente de um envio anterior: não pode ser pulado como "sem alterações"
        const bool historyPending = hasEntry && entry.historyPending;

        const std::string tempZip = Utils::AppPaths::temp() + "/backup.zip";
        std::remove(tempZip.c_str());
        auto tempGuard = Core::makeScopeGuard([&tempZip]() { std::remove(tempZip.c_str()); });
        PreparedBackupResult prep;
        {
            // Montado só durante a leitura: o upload não segura o save
            Storage::ScopedSave mount(key, Storage::SaveAccess::READ_ONLY);
            if (!mount.isMounted()) {
                Utils::Logger::logSync(key.titleId, "Falha ao montar save local.");
                report(Outcome::FAILED, "Falha ao abrir o save (feche o jogo se estiver aberto): " + label);
                return;
            }
            prep = prepareBackupArchive(mount.root(), tempZip, remote != nullptr, remote, hasEntry, entry,
                                        m_client.getMaxSizeDropRatio(), force, historyPending, &m_cancelRequested);
        }
        if (!prep.statusLog.empty()) Utils::Logger::logSync(key.titleId, prep.statusLog);

        if (prep.skip) {
            if (remote && remote->hasAppCrc32 && (!hasEntry || entry.lastSyncedSha256 != remote->appSha256)) markSynced(key, *remote);
            report(Outcome::SKIPPED, "Inalterado (pulado): " + label);
            return;
        }
        if (!prep.allowUpload) {
            if (prep.blockedBySizeDrop) {
                std::lock_guard<std::mutex> lock(m_statusMutex);
                m_summary.sizeDropBlocked.push_back(key);
            }
            report(Outcome::FAILED, "Bloqueado (" + label + "): " + prep.statusLog);
            return;
        }

        setDetail("Enviando para o Google Drive...");
        Network::SaveUpload up;
        up.titleId = key.titleId;
        up.owner = owner;
        up.zipPath = tempZip;
        up.crc32 = prep.effectiveCrc;
        up.sha256Hex = prep.sha256Hex;
        up.uncompressedSize = prep.uncompressedBytes;
        up.timestampUtc = Utils::TimeUtil::getNowUtc();
        const Network::SaveUploadResult sent = m_client.uploadSave(up, &m_cancelRequested, [this, from, span](float p, size_t, size_t) {
            m_progress.store(from + (0.2f + 0.8f * p) * span, std::memory_order_relaxed);
        });

        // Sem o arquivo principal na nuvem nada mudou: a referência de sincronização continua a mesma
        if (!sent.rootUploaded) {
            Utils::Logger::logSync(key.titleId, "Erro no upload (" + sent.errorMessage + ")");
            report(Outcome::FAILED, "Erro no upload: " + label + " (" + sent.errorMessage + ")");
            return;
        }
        Storage::ManifestEntry updated;
        updated.profileUid = owner;
        updated.titleId = key.titleId;
        updated.lastSyncedCrc32 = prep.effectiveCrc;
        updated.hasCrc = true;
        updated.lastSyncedSha256 = prep.sha256Hex;
        updated.hasSha256 = !prep.sha256Hex.empty();
        updated.lastSyncedDriveId = sent.rootFileId;
        updated.lastSyncedModifiedTime = up.timestampUtc;
        updated.lastUncompressedSize = prep.uncompressedBytes;
        updated.lastZipSize = prep.zipSizeBytes;
        updated.historyPending = !sent.historyUploaded;
        manifest.upsertEntry(updated);

        if (!sent.historyUploaded) {
            Utils::Logger::logSync(key.titleId, "Save enviado, mas a cópia no histórico falhou (" + sent.errorMessage + ")");
            report(Outcome::FAILED, "Save enviado, mas sem cópia no histórico: " + label + " (" + sent.errorMessage + ")");
            return;
        }
        collectOldSnapshots(key.titleId, owner, sent.rootFileId, sent.snapshotFileId);
        report(Outcome::DONE, "Backup concluído: " + label);
    }

    // ------------------------------------------------------------------ Restauração

    void SyncEngine::markSynced(const Storage::SaveKey& key, const Network::DriveFileInfo& file) {
        if (!file.hasAppCrc32 && !file.hasAppSha256) return;
        Storage::ManifestEntry e;
        e.profileUid = Storage::ownerTag(key);
        e.titleId = key.titleId;
        e.lastSyncedCrc32 = file.appCrc32;
        e.hasCrc = file.hasAppCrc32;
        e.lastSyncedSha256 = file.appSha256;
        e.hasSha256 = file.hasAppSha256;
        e.lastSyncedDriveId = file.id;
        e.lastSyncedModifiedTime = file.modifiedTime;
        e.lastUncompressedSize = file.appUncompressedSize;
        m_saveManager.manifest().upsertEntry(e);
    }

    void SyncEngine::restoreAll() {
        if (!Utils::TimeUtil::isTimestampSane(Utils::TimeUtil::getNowUtc())) {
            report(Outcome::FAILED, "Relógio do console descalibrado (antes de 2025). Ajuste a data antes de restaurar todos.");
            return;
        }
        const AccountUid uid = refreshActiveUid();
        std::vector<Network::DriveFileInfo> files;
        std::string err;
        if (!m_client.listDriveSaves(files, &err, &m_cancelRequested)) {
            report(Outcome::FAILED, "Não foi possível consultar o Google Drive: " + err);
            return;
        }
        const std::vector<RestoreTarget> targets = selectRestoreTargets(files, uid);
        if (targets.empty()) {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_summary.logMessages.push_back("Nenhum save encontrado na pasta do Drive.");
            return;
        }

        const float span = 1.0f / static_cast<float>(targets.size());
        for (size_t i = 0; i < targets.size(); ++i) {
            if (cancelled()) {
                report(Outcome::FAILED, "");
                return;
            }
            const RestoreTarget& t = targets[i];
            const std::string label = Utils::TitleResolver::instance().formatTitleForLog(t.key.titleId);
            const float from = static_cast<float>(i) * span;
            m_progress.store(from, std::memory_order_relaxed);
            setStatus(label, "Comparando com o save do console...");

            if (t.source == RestoreSource::OTHER_PROFILE) {
                report(Outcome::KEPT, "De outro perfil (restaure individualmente): " + label);
                continue;
            }

            const Storage::LocalSaveStats local = m_saveManager.getLocalSaveStats(t.key, &m_cancelRequested);
            Storage::ManifestEntry entry;
            const bool hasEntry = m_saveManager.manifest().getEntry(Storage::ownerTag(t.key), t.key.titleId, entry);

            BulkRestoreInput in;
            in.localExists = local.exists;
            in.localEmpty = local.empty;
            in.hasLocalCrc = local.hasCrc;
            in.localCrc = local.crc32;
            in.hasRemoteCrc = t.file.hasAppCrc32;
            in.remoteCrc = t.file.appCrc32;
            // Um arquivo antigo não diz de qual perfil é: nunca substitui um save existente em lote
            in.hasLastSyncedCrc = hasEntry && entry.hasCrc && t.source == RestoreSource::OWN;
            in.lastSyncedCrc = entry.lastSyncedCrc32;

            switch (decideBulkRestore(in)) {
                case BulkRestoreDecision::RESTORE:
                    restoreOne(t.key, t.file, true, from, span);
                    break;
                case BulkRestoreDecision::IN_SYNC:
                    if (!hasEntry || entry.lastSyncedCrc32 != t.file.appCrc32) markSynced(t.key, t.file);
                    report(Outcome::SKIPPED, "Já sincronizado: " + label);
                    break;
                case BulkRestoreDecision::KEEP_LOCAL:
                    Utils::Logger::logRestore(t.key.titleId, "Restaurar Todos: save local preservado (tem alterações que não estão na nuvem).");
                    report(Outcome::KEPT, "Save local preservado (restaure individualmente se quiser): " + label);
                    break;
                case BulkRestoreDecision::UNREADABLE:
                    report(Outcome::FAILED, "Não foi possível ler o save local, nada foi alterado: " + label);
                    break;
            }
        }
    }

    void SyncEngine::restoreOne(const Storage::SaveKey& key, const Network::DriveFileInfo& file, bool updateBase, float from, float span) {
        const std::string label = Utils::TitleResolver::instance().formatTitleForLog(key.titleId);
        setStatus(label, "Baixando save do Google Drive...");

        const std::string tempZip = Utils::AppPaths::temp() + "/restore.zip";
        std::remove(tempZip.c_str());
        auto tempGuard = Core::makeScopeGuard([&tempZip]() { std::remove(tempZip.c_str()); });

        std::string err;
        if (!m_client.downloadFile(file.id, tempZip, &m_cancelRequested, [this, from, span, expected = file.size](float p, size_t current, size_t total) {
                if (total == 0U && expected > 0U) p = std::min(1.0f, static_cast<float>(current) / static_cast<float>(expected));
                m_progress.store(from + 0.7f * p * span, std::memory_order_relaxed);
            }, &err)) {
            report(Outcome::FAILED, "Falha no download: " + label + " (" + err + ")");
            return;
        }
        m_progress.store(from + 0.7f * span, std::memory_order_relaxed);
        applyRestore(key, tempZip, updateBase ? &file : nullptr);
    }

    void SyncEngine::applyRestore(const Storage::SaveKey& key, const std::string& zipPath, const Network::DriveFileInfo* newBase) {
        const std::string label = Utils::TitleResolver::instance().formatTitleForLog(key.titleId);
        setDetail("Criando backup preventivo e restaurando...");
        const Storage::TransactionalRestoreResult res = Storage::SaveManager::restoreSaveFromZip(key, zipPath, &m_cancelRequested);
        if (!res.success) {
            // Save alterado precisa aparecer mesmo que o usuário tenha cancelado
            report(Outcome::FAILED, "Erro na restauração: " + label + " (" + res.errorMessage + ")", res.saveDamaged);
            return;
        }
        if (newBase) markSynced(key, *newBase);
        report(Outcome::DONE, "Restaurado: " + label);
    }

    // ------------------------------------------------------------------ Retenção

    void SyncEngine::collectOldSnapshots(u64 titleId, const std::string& owner, const std::string& rootFileId, const std::string& newSnapId) {
        RetentionPolicy policy;
        policy.keepRecentCount = m_client.getMaxSnapshots();
        policy.keepWeeklyCount = m_client.getMaxWeeklySnapshots();
        policy.dryRun = m_client.isDryRunEnabled();
        if (policy.keepRecentCount <= 0) return; // 0 = guardar tudo

        std::vector<Network::DriveSnapshotVersion> versions;
        std::string err;
        if (!m_client.listGameVersions(titleId, owner, versions, &err, &m_cancelRequested)) {
            Utils::Logger::logSync(titleId, "Limpeza do histórico adiada: " + err);
            return;
        }
        const RetentionPlan plan = planSnapshotRetention(versions, policy, rootFileId, newSnapId);
        for (const auto& item : plan.toRemove) {
            if (cancelled()) return;
            Utils::Logger::logSync(titleId, std::string(policy.dryRun ? "[DRY-RUN] " : "") + "REMOVE " + item.fileName +
                                                " [regra=" + item.rule + ", semana=" + item.isoWeek + "]");
            if (!policy.dryRun && !m_client.trashFile(item.fileId, &m_cancelRequested)) {
                Utils::Logger::logSync(titleId, "Aviso: não foi possível mover a versão antiga para a lixeira (" + item.fileId + ").");
            }
        }
    }

} // namespace Core
