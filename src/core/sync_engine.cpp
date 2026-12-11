#include "sync_engine.hpp"
#include "safety_guards.hpp"
#include "sync_intelligence.hpp"
#include "../storage/zip_util.hpp"
#include "../utils/log.hpp"
#include "../utils/time_util.hpp"
#include "../utils/title_resolver.hpp"
#include <cstdio>
#include <unordered_map>
#include <sys/stat.h>

#if defined(_WIN32)
#include <direct.h>
#define MKDIR_S(p) _mkdir(p)
#else
#define MKDIR_S(p) mkdir(p, 0777)
#endif

namespace Core {

    namespace {
        struct PreparedBackupResult {
            bool skip = false;
            bool allowUpload = false;
            bool sizeDropWarningForced = false;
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

            UploadGuardInput guardIn;
            guardIn.localFileCount = fileCount;
            guardIn.localUncompressedBytes = dirBytes;
            guardIn.hasLocalSha256 = hasDigest;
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
                out.statusLog = preCheck.reason;
                return out;
            }
            out.sizeDropWarningForced = preCheck.sizeDropWarningForced;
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

            if (!Storage::ZipUtil::zipDirectory(saveDir, tempZipStr, cancelToken)) {
                out.statusLog = "Falha na compactação PKZIP do save local.";
                return out;
            }

            struct stat zipStat{};
            uint64_t zipSizeBytes = 0;
            if (stat(tempZipStr.c_str(), &zipStat) == 0 && zipStat.st_size > 0) {
                zipSizeBytes = static_cast<uint64_t>(zipStat.st_size);
            }

            uint64_t verifiedBytes = 0;
            uint64_t verifiedFiles = 0;
            std::string zipErr;
            bool integrityOk = Storage::ZipUtil::verifyZipIntegrity(
                tempZipStr,
                &verifiedBytes,
                &verifiedFiles,
                &zipErr,
                cancelToken
            );

            guardIn.checkZip = true;
            guardIn.zipIntegrityOk = integrityOk;
            guardIn.zipSizeBytes = zipSizeBytes;
            guardIn.zipErrorDetail = zipErr;

            UploadGuardResult postCheck = evaluateUploadGuard(guardIn);
            if (postCheck.decision != UploadGuardDecision::ALLOW_UPLOAD) {
                out.statusLog = postCheck.reason;
                return out;
            }

            u32 effectiveCrc = dirCrc;
            if (!hasDigest) {
                Storage::ZipUtil::calculateFileCrc32(tempZipStr, effectiveCrc);
            }

            keepTempZip = true;
            out.allowUpload = true;
            out.effectiveCrc = effectiveCrc;
            out.sha256Hex = std::move(dirSha);
            out.uncompressedBytes = (verifiedBytes > 0) ? verifiedBytes : dirBytes;
            out.zipSizeBytes = zipSizeBytes;
            return out;
        }
    } // namespace

    SyncEngine::SyncEngine(Network::DriveClient& client, Storage::SaveManager& saveManager, StateMachine& stateMachine)
        : m_client(client),
          m_saveManager(saveManager),
          m_stateMachine(stateMachine),
          m_isRunning(false),
          m_cancelRequested(false),
          m_progress(0.0f) {
        Storage::SaveManager::getActiveAccount(m_activeUid);
    }

    SyncEngine::~SyncEngine() {
        requestCancel();
        if (m_workerThread.joinable()) {
            m_workerThread.join();
        }
    }

    void SyncEngine::requestCancel() {
        m_cancelRequested.store(true, std::memory_order_relaxed);
    }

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

    void SyncEngine::poll() {
        if (!m_isRunning.load(std::memory_order_relaxed) && m_workerThread.joinable()) {
            m_workerThread.join();
        }
    }

    bool SyncEngine::startFullBackup(bool force) {
        if (m_isRunning.load(std::memory_order_relaxed)) return false;
        poll();

        m_opForceUpload = force;
        m_cancelRequested.store(false, std::memory_order_relaxed);
        m_progress.store(0.0f, std::memory_order_relaxed);
        m_isRunning.store(true, std::memory_order_relaxed);
        m_stateMachine.setActiveOperation(OperationType::FULL_BACKUP);
        m_stateMachine.setEngineState(EngineState::PROCESSING);
        m_stateMachine.setScreen(Screen::OPERATION_PROGRESS);

        {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_currentGame = "Iniciando...";
            m_statusDetail = "Escanendo partição de saves...";
            m_summary = OperationSummary{};
        }

        m_workerThread = std::thread(&SyncEngine::runWorker, this, OperationType::FULL_BACKUP);
        return true;
    }

    bool SyncEngine::startFullRestore() {
        if (m_isRunning.load(std::memory_order_relaxed)) return false;
        poll();

        m_cancelRequested.store(false, std::memory_order_relaxed);
        m_progress.store(0.0f, std::memory_order_relaxed);
        m_isRunning.store(true, std::memory_order_relaxed);
        m_stateMachine.setActiveOperation(OperationType::FULL_RESTORE);
        m_stateMachine.setEngineState(EngineState::PROCESSING);
        m_stateMachine.setScreen(Screen::OPERATION_PROGRESS);

        {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_currentGame = "Iniciando...";
            m_statusDetail = "Conectando ao Google Drive...";
            m_summary = OperationSummary{};
        }

        m_workerThread = std::thread(&SyncEngine::runWorker, this, OperationType::FULL_RESTORE);
        return true;
    }

    bool SyncEngine::startTestConnection() {
        if (m_isRunning.load(std::memory_order_relaxed)) return false;
        poll();

        m_cancelRequested.store(false, std::memory_order_relaxed);
        m_progress.store(0.0f, std::memory_order_relaxed);
        m_isRunning.store(true, std::memory_order_relaxed);
        m_stateMachine.setActiveOperation(OperationType::TEST_CONNECTION);
        m_stateMachine.setEngineState(EngineState::PROCESSING);
        m_stateMachine.setScreen(Screen::OPERATION_PROGRESS);

        {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_currentGame = "Google Drive API";
            m_statusDetail = "Validando autenticação e conectividade...";
            m_summary = OperationSummary{};
        }

        m_workerThread = std::thread(&SyncEngine::runWorker, this, OperationType::TEST_CONNECTION);
        return true;
    }

    bool SyncEngine::startSingleBackup(u64 titleId, const std::string& displayName, bool force) {
        if (m_isRunning.load(std::memory_order_relaxed)) return false;
        poll();

        m_opForceUpload = force;
        m_targetTitleId = titleId;
        m_targetDisplayName = displayName;
        m_cancelRequested.store(false, std::memory_order_relaxed);
        m_progress.store(0.0f, std::memory_order_relaxed);
        m_isRunning.store(true, std::memory_order_relaxed);
        m_stateMachine.setActiveOperation(OperationType::SINGLE_GAME_BACKUP);
        m_stateMachine.setEngineState(EngineState::PROCESSING);
        m_stateMachine.setScreen(Screen::OPERATION_PROGRESS);

        {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_currentGame = displayName.empty() ? "Backup Individual" : displayName;
            m_statusDetail = "Preparando backup do jogo selecionado...";
            m_summary = OperationSummary{};
        }

        m_workerThread = std::thread(&SyncEngine::runWorker, this, OperationType::SINGLE_GAME_BACKUP);
        return true;
    }

    bool SyncEngine::startSingleRestore(const Network::DriveFileInfo& driveFile, const std::string& displayName) {
        if (m_isRunning.load(std::memory_order_relaxed)) return false;
        poll();

        m_targetDriveFile = driveFile;
        m_targetTitleId = driveFile.titleId;
        m_targetDisplayName = displayName;
        m_cancelRequested.store(false, std::memory_order_relaxed);
        m_progress.store(0.0f, std::memory_order_relaxed);
        m_isRunning.store(true, std::memory_order_relaxed);
        m_stateMachine.setActiveOperation(OperationType::SINGLE_GAME_RESTORE);
        m_stateMachine.setEngineState(EngineState::PROCESSING);
        m_stateMachine.setScreen(Screen::OPERATION_PROGRESS);

        {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_currentGame = displayName.empty() ? driveFile.name : displayName;
            m_statusDetail = "Baixando save selecionado do Google Drive...";
            m_summary = OperationSummary{};
        }

        m_workerThread = std::thread(&SyncEngine::runWorker, this, OperationType::SINGLE_GAME_RESTORE);
        return true;
    }

    void SyncEngine::runWorker(OperationType op) {
        if (op == OperationType::FULL_BACKUP) {
            doBackupAll();
        } else if (op == OperationType::FULL_RESTORE) {
            doRestoreAll();
        } else if (op == OperationType::SINGLE_GAME_BACKUP) {
            doBackupSingle();
        } else if (op == OperationType::SINGLE_GAME_RESTORE) {
            doRestoreSingle();
        } else if (op == OperationType::TEST_CONNECTION) {
            doTestConnection();
        }

        m_isRunning.store(false, std::memory_order_relaxed);
        bool cancelled = m_cancelRequested.load(std::memory_order_relaxed);
        if (cancelled) {
            m_stateMachine.setEngineState(EngineState::CANCELLED);
        } else {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_stateMachine.setEngineState(m_summary.failCount == 0 ? EngineState::COMPLETED_SUCCESS : EngineState::COMPLETED_ERROR);
        }
    }

    void SyncEngine::doBackupAll() {
        AutoSleepGuard sleepGuard;
        Storage::SaveManager::getActiveAccount(m_activeUid);
        std::vector<Storage::GameSaveInfo> localSaves = m_saveManager.listAvailableSaves(m_activeUid);

        if (localSaves.empty()) {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_summary.finished = true;
            m_summary.success = true;
            m_summary.logMessages.push_back("Nenhum save encontrado no console.");
            return;
        }

        MKDIR_S("sdmc:/config");
        MKDIR_S("sdmc:/config/gdrive-sync");
        MKDIR_S("sdmc:/config/gdrive-sync/temp");

        std::string uidStr = Storage::SaveManager::formatUid(m_activeUid);
        std::unordered_map<u64, Network::DriveFileInfo> remoteByTitle;
        for (auto& rf : m_client.listDriveSaves(nullptr, &m_cancelRequested)) {
            if (rf.titleId != 0) {
                remoteByTitle[rf.titleId] = std::move(rf);
            }
        }

        bool effectiveForce = m_opForceUpload || m_forceUpload || m_client.isForceUploadEnabled();
        double maxDropRatio = m_client.getMaxSizeDropRatio();

        size_t total = localSaves.size();
        for (size_t i = 0; i < total; ++i) {
            if (m_cancelRequested.load(std::memory_order_relaxed)) break;

            const auto& save = localSaves[i];
            u64 tid = save.titleId;
            char tidHex[32];
            std::snprintf(tidHex, sizeof(tidHex), "%016llX", static_cast<unsigned long long>(tid));
            std::string titleLabel = Utils::TitleResolver::instance().formatTitleForLog(tid);

            {
                std::lock_guard<std::mutex> lock(m_statusMutex);
                m_currentGame = titleLabel;
                m_statusDetail = "Calculando SHA-256 e integridade do save...";
                m_progress.store(static_cast<float>(i) / static_cast<float>(total), std::memory_order_relaxed);
            }

            std::string tempZip = "sdmc:/config/gdrive-sync/temp/backup_" + std::string(tidHex) + ".zip";
            std::remove(tempZip.c_str());

            auto remIt = remoteByTitle.find(tid);
            bool remoteRootExists = (remIt != remoteByTitle.end());
            const Network::DriveFileInfo* remotePtr = remoteRootExists ? &remIt->second : nullptr;
            Storage::ManifestEntry manifestEntry;
            bool hasManifestEntry = m_manifest.getEntry(uidStr, tid, manifestEntry);
            PreparedBackupResult prep;

#ifdef __SWITCH__
            Core::ScopedMountedSave mountGuard(tid, m_activeUid, true);
            if (!mountGuard.isMounted()) {
                Utils::Logger::logSync(tid, "Falha ao montar save local.");
                std::lock_guard<std::mutex> lock(m_statusMutex);
                m_summary.failCount++;
                m_summary.logMessages.push_back("Falha ao montar save: " + titleLabel);
                continue;
            }
            prep = prepareBackupArchive(
                "save:/",
                tempZip,
                remoteRootExists,
                remotePtr,
                hasManifestEntry,
                manifestEntry,
                maxDropRatio,
                effectiveForce,
                &m_cancelRequested
            );
#else
            std::string mockDir = "sdmc:/config/gdrive-sync/temp/mock_" + std::string(tidHex);
            MKDIR_S(mockDir.c_str());
            if (auto mf = Core::openFile((mockDir + "/data.bin").c_str(), "wb")) {
                if (std::fwrite("DATA", 1, 4, mf.get()) != 4U) {
                    Utils::Logger::log("SYNC", "Falha ao gravar arquivo mock local.");
                }
            }
            prep = prepareBackupArchive(
                mockDir,
                tempZip,
                remoteRootExists,
                remotePtr,
                hasManifestEntry,
                manifestEntry,
                maxDropRatio,
                effectiveForce,
                &m_cancelRequested
            );
#endif

            if (prep.skip) {
                Utils::Logger::logSync(tid, prep.statusLog);
                std::lock_guard<std::mutex> lock(m_statusMutex);
                m_summary.skippedCount++;
                m_summary.logMessages.push_back("Inalterado (pulado): " + titleLabel);
                continue;
            }

            if (!prep.allowUpload) {
                Utils::Logger::logSync(tid, prep.statusLog);
                std::lock_guard<std::mutex> lock(m_statusMutex);
                m_summary.failCount++;
                m_summary.logMessages.push_back("Bloqueado (" + titleLabel + "): " + prep.statusLog);
                continue;
            }

            if (prep.sizeDropWarningForced && !prep.statusLog.empty()) {
                Utils::Logger::logSync(tid, prep.statusLog);
            }

            std::time_t now = Utils::TimeUtil::getNowUtc();

            {
                std::lock_guard<std::mutex> lock(m_statusMutex);
                m_statusDetail = "Enviando para o Google Drive...";
            }

            std::string upErr;
            std::string uploadedRootId;
            std::string uploadedSnapId;
            bool upOk = m_client.uploadSaveLockstep(
                tid,
                uidStr,
                tempZip,
                prep.effectiveCrc,
                now,
                &m_cancelRequested,
                [this, i, total](float p, size_t, size_t) {
                    float overall = (static_cast<float>(i) + p) / static_cast<float>(total);
                    m_progress.store(overall, std::memory_order_relaxed);
                },
                &upErr,
                prep.uncompressedBytes,
                &uploadedRootId,
                &uploadedSnapId,
                prep.sha256Hex
            );

            std::remove(tempZip.c_str());

            if (upOk) {
                m_saveManager.setLocalSaveTimestamp(tid, now);
                Storage::ManifestEntry updated;
                updated.profileUid = uidStr;
                updated.titleId = tid;
                updated.lastSyncedCrc32 = prep.effectiveCrc;
                updated.hasCrc = true;
                updated.lastSyncedSha256 = prep.sha256Hex;
                updated.hasSha256 = !prep.sha256Hex.empty();
                updated.lastSyncedDriveId = uploadedRootId;
                updated.lastSyncedModifiedTime = now;
                updated.lastUncompressedSize = prep.uncompressedBytes;
                updated.lastZipSize = prep.zipSizeBytes;
                m_manifest.upsertEntry(updated);
                runPostUploadSnapshotGc(tid, uidStr, uploadedRootId, uploadedSnapId);

                std::lock_guard<std::mutex> lock(m_statusMutex);
                m_summary.successCount++;
                m_summary.logMessages.push_back("Backup concluído: " + titleLabel);
            } else {
                Utils::Logger::logSync(tid, "Erro no upload (" + upErr + ")");
                std::lock_guard<std::mutex> lock(m_statusMutex);
                m_summary.failCount++;
                m_summary.logMessages.push_back("Erro no upload: " + titleLabel + " (" + upErr + ")");
            }
        }

        std::lock_guard<std::mutex> lock(m_statusMutex);
        m_summary.finished = true;
        m_summary.totalProcessed = static_cast<int>(total);
        m_summary.success = (m_summary.failCount == 0);
        m_progress.store(1.0f, std::memory_order_relaxed);
    }

    void SyncEngine::doRestoreAll() {
        AutoSleepGuard sleepGuard;
        std::string listErr;
        std::vector<Network::DriveFileInfo> driveSaves = m_client.listDriveSaves(&listErr, &m_cancelRequested);

        if (driveSaves.empty()) {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_summary.finished = true;
            m_summary.success = true;
            m_summary.logMessages.push_back("Nenhum save encontrado na pasta do Drive.");
            return;
        }

        MKDIR_S("sdmc:/config/gdrive-sync/temp");
        size_t total = driveSaves.size();

        for (size_t i = 0; i < total; ++i) {
            if (m_cancelRequested.load(std::memory_order_relaxed)) break;

            const auto& file = driveSaves[i];
            u64 tid = file.titleId;
            std::time_t driveTs = file.modifiedTime;
            std::time_t localTs = m_saveManager.getLocalSaveTimestamp(tid, m_activeUid);

            // Trava de Sanidade RTC: se relógio do Switch for menor que 2025, bloqueia restauração automática
            if (!Utils::TimeUtil::isTimestampSane(localTs) && localTs > 0) {
                std::lock_guard<std::mutex> lock(m_statusMutex);
                m_summary.failCount++;
                m_summary.logMessages.push_back("Trava RTC acionada: relógio local descalibrado (< 2025).");
                continue;
            }

            if (driveTs <= localTs && localTs > 0) {
                std::lock_guard<std::mutex> lock(m_statusMutex);
                m_summary.successCount++;
                m_summary.logMessages.push_back("Já sincronizado: " + file.name);
                continue;
            }

            {
                std::lock_guard<std::mutex> lock(m_statusMutex);
                m_currentGame = file.name;
                m_statusDetail = "Baixando snapshot da nuvem...";
                m_progress.store(static_cast<float>(i) / static_cast<float>(total), std::memory_order_relaxed);
            }

            std::string tempZip = "sdmc:/config/gdrive-sync/temp/dl_" + file.id + ".zip";
            std::remove(tempZip.c_str());

            std::string dlErr;
            bool dlOk = m_client.downloadFile(file.id, tempZip, &m_cancelRequested, nullptr, &dlErr);

            if (!dlOk) {
                std::lock_guard<std::mutex> lock(m_statusMutex);
                m_summary.failCount++;
                m_summary.logMessages.push_back("Falha no download: " + file.name + " (" + dlErr + ")");
                continue;
            }

            {
                std::lock_guard<std::mutex> lock(m_statusMutex);
                m_statusDetail = "Restaurando com transação atômica...";
            }

            auto res = Storage::SaveManager::restoreSaveFromZip(tid, m_activeUid, tempZip, &m_cancelRequested);
            std::remove(tempZip.c_str());

            std::lock_guard<std::mutex> lock(m_statusMutex);
            if (res.success) {
                m_saveManager.setLocalSaveTimestamp(tid, driveTs);
                if (file.hasAppCrc32 || file.hasAppSha256) {
                    Storage::ManifestEntry updated;
                    updated.profileUid = Storage::SaveManager::formatUid(m_activeUid);
                    updated.titleId = tid;
                    updated.lastSyncedCrc32 = file.appCrc32;
                    updated.hasCrc = file.hasAppCrc32;
                    updated.lastSyncedSha256 = file.appSha256;
                    updated.hasSha256 = file.hasAppSha256;
                    updated.lastSyncedDriveId = file.id;
                    updated.lastSyncedModifiedTime = driveTs;
                    updated.lastUncompressedSize = file.appUncompressedSize;
                    m_manifest.upsertEntry(updated);
                }
                m_summary.successCount++;
                m_summary.logMessages.push_back("Restaurado com sucesso: " + file.name);
            } else {
                m_summary.failCount++;
                m_summary.logMessages.push_back("Erro na restauração: " + file.name + " (" + res.errorMessage + ")");
            }
        }

        std::lock_guard<std::mutex> lock(m_statusMutex);
        m_summary.finished = true;
        m_summary.totalProcessed = static_cast<int>(total);
        m_summary.success = (m_summary.failCount == 0);
        m_progress.store(1.0f, std::memory_order_relaxed);
    }

    void SyncEngine::doBackupSingle() {
        AutoSleepGuard sleepGuard;
        Storage::SaveManager::getActiveAccount(m_activeUid);
        u64 tid = m_targetTitleId;
        char tidHex[32];
        std::snprintf(tidHex, sizeof(tidHex), "%016llX", static_cast<unsigned long long>(tid));

        MKDIR_S("sdmc:/config");
        MKDIR_S("sdmc:/config/gdrive-sync");
        MKDIR_S("sdmc:/config/gdrive-sync/temp");

        std::string tempZip = "sdmc:/config/gdrive-sync/temp/backup_" + std::string(tidHex) + ".zip";
        std::remove(tempZip.c_str());

        {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_statusDetail = "Calculando SHA-256 e integridade do save...";
            m_progress.store(0.2f, std::memory_order_relaxed);
        }

        std::string uidStr = Storage::SaveManager::formatUid(m_activeUid);
        bool remoteRootExists = false;
        Network::DriveFileInfo matchedRemote;
        for (const auto& rf : m_client.listDriveSaves(nullptr, &m_cancelRequested)) {
            if (rf.titleId == tid) {
                remoteRootExists = true;
                matchedRemote = rf;
                break;
            }
        }
        Storage::ManifestEntry manifestEntry;
        bool hasManifestEntry = m_manifest.getEntry(uidStr, tid, manifestEntry);
        bool effectiveForce = m_opForceUpload || m_forceUpload || m_client.isForceUploadEnabled();
        double maxDropRatio = m_client.getMaxSizeDropRatio();
        PreparedBackupResult prep;

#ifdef __SWITCH__
        Core::ScopedMountedSave mountGuard(tid, m_activeUid, true);
        if (!mountGuard.isMounted()) {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_summary.finished = true;
            m_summary.totalProcessed = 1;
            m_summary.failCount = 1;
            m_summary.success = false;
            m_summary.logMessages.push_back("Falha ao montar save local: " + std::string(tidHex));
            return;
        }
        prep = prepareBackupArchive(
            "save:/",
            tempZip,
            remoteRootExists,
            remoteRootExists ? &matchedRemote : nullptr,
            hasManifestEntry,
            manifestEntry,
            maxDropRatio,
            effectiveForce,
            &m_cancelRequested
        );
#else
        std::string mockDir = "sdmc:/config/gdrive-sync/temp/mock_" + std::string(tidHex);
        MKDIR_S(mockDir.c_str());
        if (auto mf = Core::openFile((mockDir + "/data.bin").c_str(), "wb")) {
            if (std::fwrite("DATA", 1, 4, mf.get()) != 4U) {
                Utils::Logger::log("SYNC", "Falha ao gravar arquivo mock local.");
            }
        }
        prep = prepareBackupArchive(
            mockDir,
            tempZip,
            remoteRootExists,
            remoteRootExists ? &matchedRemote : nullptr,
            hasManifestEntry,
            manifestEntry,
            maxDropRatio,
            effectiveForce,
            &m_cancelRequested
        );
#endif

        if (prep.skip) {
            Utils::Logger::logSync(tid, prep.statusLog);
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_summary.finished = true;
            m_summary.totalProcessed = 1;
            m_summary.skippedCount = 1;
            m_summary.success = true;
            std::string titleLabel = Utils::TitleResolver::instance().formatTitleForLog(tid);
            m_summary.logMessages.push_back("Inalterado (pulado): " + titleLabel);
            m_progress.store(1.0f, std::memory_order_relaxed);
            return;
        }

        if (!prep.allowUpload) {
            Utils::Logger::logSync(tid, prep.statusLog);
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_summary.finished = true;
            m_summary.totalProcessed = 1;
            m_summary.failCount = 1;
            m_summary.success = false;
            m_summary.logMessages.push_back(prep.statusLog);
            m_progress.store(1.0f, std::memory_order_relaxed);
            return;
        }

        if (prep.sizeDropWarningForced && !prep.statusLog.empty()) {
            Utils::Logger::logSync(tid, prep.statusLog);
        }

        std::time_t now = Utils::TimeUtil::getNowUtc();

        {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_statusDetail = "Enviando para o Google Drive...";
            m_progress.store(0.5f, std::memory_order_relaxed);
        }

        std::string upErr;
        std::string uploadedRootId;
        std::string uploadedSnapId;
        bool upOk = m_client.uploadSaveLockstep(
            tid,
            uidStr,
            tempZip,
            prep.effectiveCrc,
            now,
            &m_cancelRequested,
            [this](float p, size_t, size_t) {
                m_progress.store(0.5f + p * 0.5f, std::memory_order_relaxed);
            },
            &upErr,
            prep.uncompressedBytes,
            &uploadedRootId,
            &uploadedSnapId,
            prep.sha256Hex
        );
        std::remove(tempZip.c_str());

        if (upOk) {
            m_saveManager.setLocalSaveTimestamp(tid, now);
            Storage::ManifestEntry updated;
            updated.profileUid = uidStr;
            updated.titleId = tid;
            updated.lastSyncedCrc32 = prep.effectiveCrc;
            updated.hasCrc = true;
            updated.lastSyncedSha256 = prep.sha256Hex;
            updated.hasSha256 = !prep.sha256Hex.empty();
            updated.lastSyncedDriveId = uploadedRootId;
            updated.lastSyncedModifiedTime = now;
            updated.lastUncompressedSize = prep.uncompressedBytes;
            updated.lastZipSize = prep.zipSizeBytes;
            m_manifest.upsertEntry(updated);
            runPostUploadSnapshotGc(tid, uidStr, uploadedRootId, uploadedSnapId);
        }

        std::lock_guard<std::mutex> lock(m_statusMutex);
        m_summary.finished = true;
        m_summary.totalProcessed = 1;
        if (upOk) {
            m_summary.successCount = 1;
            m_summary.success = true;
            std::string titleLabel = Utils::TitleResolver::instance().formatTitleForLog(tid);
            Utils::Logger::logSync(tid, "Backup individual concluído.");
            m_summary.logMessages.push_back("Backup concluído: " + titleLabel);
        } else {
            Utils::Logger::logSync(tid, "Erro no upload individual: " + upErr);
            m_summary.failCount = 1;
            m_summary.success = false;
            m_summary.logMessages.push_back("Erro no upload (" + Utils::TitleResolver::instance().formatTitleForLog(tid) + "): " + upErr);
        }
        m_progress.store(1.0f, std::memory_order_relaxed);
    }

    void SyncEngine::doRestoreSingle() {
        AutoSleepGuard sleepGuard;
        Storage::SaveManager::getActiveAccount(m_activeUid);
        const auto& file = m_targetDriveFile;
        u64 tid = file.titleId;

        MKDIR_S("sdmc:/config");
        MKDIR_S("sdmc:/config/gdrive-sync");
        MKDIR_S("sdmc:/config/gdrive-sync/temp");

        std::string tempZip = "sdmc:/config/gdrive-sync/temp/dl_" + file.id + ".zip";
        std::remove(tempZip.c_str());

        {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_statusDetail = "Baixando save do Google Drive...";
            m_progress.store(0.1f, std::memory_order_relaxed);
        }

        std::string dlErr;
        bool dlOk = m_client.downloadFile(
            file.id,
            tempZip,
            &m_cancelRequested,
            [this](float p, size_t, size_t) {
                m_progress.store(0.1f + p * 0.6f, std::memory_order_relaxed);
            },
            &dlErr
        );

        if (!dlOk) {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_summary.finished = true;
            m_summary.totalProcessed = 1;
            m_summary.failCount = 1;
            m_summary.success = false;
            m_summary.logMessages.push_back("Falha no download: " + dlErr);
            m_progress.store(1.0f, std::memory_order_relaxed);
            return;
        }

        {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_statusDetail = "Criando backup preventivo e restaurando save:/...";
            m_progress.store(0.8f, std::memory_order_relaxed);
        }

        auto res = Storage::SaveManager::restoreSaveFromZip(tid, m_activeUid, tempZip, &m_cancelRequested);
        std::remove(tempZip.c_str());

        std::lock_guard<std::mutex> lock(m_statusMutex);
        m_summary.finished = true;
        m_summary.totalProcessed = 1;
        if (res.success) {
            m_saveManager.setLocalSaveTimestamp(tid, file.modifiedTime);
            if (file.hasAppCrc32 || file.hasAppSha256) {
                Storage::ManifestEntry updated;
                updated.profileUid = Storage::SaveManager::formatUid(m_activeUid);
                updated.titleId = tid;
                updated.lastSyncedCrc32 = file.appCrc32;
                updated.hasCrc = file.hasAppCrc32;
                updated.lastSyncedSha256 = file.appSha256;
                updated.hasSha256 = file.hasAppSha256;
                updated.lastSyncedDriveId = file.id;
                updated.lastSyncedModifiedTime = file.modifiedTime;
                updated.lastUncompressedSize = file.appUncompressedSize;
                m_manifest.upsertEntry(updated);
            }
            m_summary.successCount = 1;
            m_summary.success = true;
            m_summary.logMessages.push_back("Restaurado: " + (m_targetDisplayName.empty() ? file.name : m_targetDisplayName));
        } else {
            m_summary.failCount = 1;
            m_summary.success = false;
            m_summary.logMessages.push_back("Erro: " + res.errorMessage);
        }
        m_progress.store(1.0f, std::memory_order_relaxed);
    }

    void SyncEngine::doTestConnection() {
        std::string err;
        bool ok = m_client.testConnection(&err);

        std::lock_guard<std::mutex> lock(m_statusMutex);
        m_summary.finished = true;
        m_summary.totalProcessed = 1;
        if (ok) {
            m_summary.success = true;
            m_summary.successCount = 1;
            m_summary.logMessages.push_back("Conexão com Google Drive API bem-sucedida!");
        } else {
            m_summary.success = false;
            m_summary.failCount = 1;
            m_summary.logMessages.push_back("Falha na conexão: " + err);
        }
        m_progress.store(1.0f, std::memory_order_relaxed);
    }

    void SyncEngine::runPostUploadSnapshotGc(
        u64 titleId,
        std::string_view uidStr,
        std::string_view rootFileId,
        std::string_view newSnapId,
        bool uploadSucceeded
    ) {
        if (!uploadSucceeded) {
            Utils::Logger::logSync(titleId, "Retenção abortada: upload atual falhou; backups anteriores preservados.");
            return;
        }

        int maxRecent = m_client.getMaxSnapshots();
        int maxWeekly = m_client.getMaxWeeklySnapshots();
        if (maxRecent <= 0 && maxWeekly <= 0) {
            return;
        }

        Core::RetentionPolicy policy;
        policy.keepRecentCount = maxRecent;
        policy.keepWeeklyCount = maxWeekly;
        policy.dryRun = (m_dryRun || m_client.isDryRunEnabled());
        policy.uploadSucceeded = true;
        policy.useTrashInsteadOfDelete = true;

        auto versions = m_client.listGameVersions(titleId, uidStr, nullptr, &m_cancelRequested);
        auto plan = Core::planSnapshotRetention(versions, policy, rootFileId, newSnapId);
        std::string prefix = policy.dryRun ? "[DRY-RUN] " : "";

        for (const auto& k : plan.kept) {
            Utils::Logger::logSync(
                titleId,
                prefix + "KEEP " + k.fileName + " [regra=" + k.rule + ", semana=" + k.isoWeek + "]"
            );
        }

        for (const auto& item : plan.toRemove) {
            if (m_cancelRequested.load(std::memory_order_relaxed)) break;
            Utils::Logger::logSync(
                titleId,
                prefix + "REMOVE " + item.fileName + " [regra=" + item.rule + ", semana=" + item.isoWeek + "]"
            );
            if (!policy.dryRun) {
                if (!m_client.trashFile(item.fileId, &m_cancelRequested)) {
                    Utils::Logger::logSync(
                        titleId,
                        "Aviso não-fatal: falha ao mover snapshot excedente para lixeira (" + item.fileId + ")."
                    );
                }
            }
        }
    }

} // namespace Core
