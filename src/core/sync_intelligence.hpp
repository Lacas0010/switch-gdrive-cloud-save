#pragma once
#include "../common.hpp"
#include "../network/drive_client.hpp"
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

    SyncConflictStatus evaluateConflictStatus(const SyncStateInput& in) noexcept;

    bool shouldSkipUnchangedBackup(
        bool hasLocalCrc,
        u32 localCrc,
        bool hasManifestEntry,
        const Storage::ManifestEntry& manifest,
        bool remoteRootExists
    ) noexcept;

    std::vector<std::string> selectSnapshotsToDelete(
        const std::vector<Network::DriveSnapshotVersion>& snapshots,
        int maxSnapshots,
        std::string_view protectedRootFileId = "",
        std::string_view newlyCreatedSnapshotId = ""
    );

} // namespace Core
