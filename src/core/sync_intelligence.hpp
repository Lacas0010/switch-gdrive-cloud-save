#pragma once
#include "../common.hpp"
#include "../network/drive_client.hpp"
#include "../storage/save_fs.hpp"
#include "../storage/sync_manifest.hpp"
#include <ctime>
#include <string>
#include <string_view>
#include <vector>

namespace Core {

    enum class SyncConflictStatus {
        IN_SYNC,
        LOCAL_NEWER,
        CLOUD_NEWER,
        DIVERGENT_CONFLICT,
        NEW_FOR_CONSOLE
    };

    struct SyncStateInput {
        bool hasLocalSave = false;
        bool hasLocalCrc = false;
        u32 localCrc = 0;
        bool hasRemoteCrc = false;
        u32 remoteCrc = 0;
        bool hasLastSyncedCrc = false;
        u32 lastSyncedCrc = 0;
        std::time_t localModifiedTime = 0;
        std::time_t remoteModifiedTime = 0;
    };

    enum class UploadGuardDecision {
        ALLOW_UPLOAD,
        SKIP_UNCHANGED_SHA256,
        BLOCK_EMPTY_SAVE,
        BLOCK_CORRUPT_ZIP,
        BLOCK_SIZE_DROP
    };

    struct UploadGuardInput {
        uint64_t localFileCount = 0;
        uint64_t localUncompressedBytes = 0;
        bool hasLocalSha256 = false;
        std::string localSha256;
        bool remoteRootExists = false;
        bool hasLastValidSha256 = false;
        std::string lastValidSha256;
        uint64_t lastValidSizeBytes = 0;
        double maxSizeDropRatio = 0.30;
        bool checkZip = false;
        bool zipIntegrityOk = true;
        uint64_t zipSizeBytes = 0;
        std::string zipErrorDetail;
        bool forceUpload = false;
    };

    struct UploadGuardResult {
        UploadGuardDecision decision = UploadGuardDecision::ALLOW_UPLOAD;
        bool sizeDropWarningForced = false;
        double dropRatio = 0.0;
        std::string reason;
    };

    UploadGuardResult evaluateUploadGuard(const UploadGuardInput& in);

    SyncConflictStatus evaluateConflictStatus(const SyncStateInput& in) noexcept;

    // "Restaurar Todos" só sobrescreve quando o conteúdo local é exatamente o do último sync
    // (portanto já está na nuvem) ou quando não há nada a perder. Datas não participam da decisão.
    enum class BulkRestoreDecision {
        RESTORE,
        IN_SYNC,
        KEEP_LOCAL,
        UNREADABLE
    };

    struct BulkRestoreInput {
        bool localExists = false;
        bool localEmpty = false;
        bool hasLocalCrc = false;
        u32 localCrc = 0;
        bool hasRemoteCrc = false;
        u32 remoteCrc = 0;
        bool hasLastSyncedCrc = false;
        u32 lastSyncedCrc = 0;
    };

    BulkRestoreDecision decideBulkRestore(const BulkRestoreInput& in) noexcept;

    enum class RestoreSource {
        OWN,          // Do perfil ativo ou do próprio console
        LEGACY,       // save_<TID>.zip, sem identificação do perfil
        OTHER_PROFILE // Perfil diferente (inclusive o mesmo usuário em outro console)
    };

    struct RestoreTarget {
        Network::DriveFileInfo file;
        Storage::SaveKey key; // Onde o arquivo seria restaurado
        RestoreSource source = RestoreSource::OWN;
    };

    // Relaciona os arquivos do Drive ao perfil ativo: um por save, o mais recente.
    // Arquivos antigos ou de outros perfis só aparecem se o perfil ainda não tem o seu.
    std::vector<RestoreTarget> selectRestoreTargets(
        const std::vector<Network::DriveFileInfo>& files,
        const AccountUid& activeUid
    );

    enum class RetentionAction {
        KEEP,
        REMOVE
    };

    struct RetentionPolicy {
        int keepRecentCount = 5;
        int keepWeeklyCount = 8;
        bool dryRun = false;
        bool uploadSucceeded = true;
    };

    struct RetentionDecision {
        std::string fileId;
        std::string fileName;
        u64 titleId = 0;
        std::time_t timestampUtc = 0;
        std::string isoWeek;
        RetentionAction action = RetentionAction::KEEP;
        std::string rule;
    };

    struct RetentionPlan {
        std::vector<RetentionDecision> kept;
        std::vector<RetentionDecision> toRemove;
        bool abortedDueToUploadFailure = false;
    };

    std::string computeIsoWeekKey(std::time_t timestampUtc);

    RetentionPlan planSnapshotRetention(
        const std::vector<Network::DriveSnapshotVersion>& snapshots,
        const RetentionPolicy& policy,
        std::string_view protectedRootFileId = "",
        std::string_view newlyCreatedSnapshotId = ""
    );

} // namespace Core
