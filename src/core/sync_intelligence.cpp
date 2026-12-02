#include "sync_intelligence.hpp"
#include <algorithm>

namespace Core {

    namespace {
        bool startsWithRootPrefix(std::string_view name) noexcept {
            return name.size() >= 5 &&
                   (name[0] == 's' || name[0] == 'S') &&
                   (name[1] == 'a' || name[1] == 'A') &&
                   (name[2] == 'v' || name[2] == 'V') &&
                   (name[3] == 'e' || name[3] == 'E') &&
                   name[4] == '_';
        }
    } // namespace

    SyncConflictStatus evaluateConflictStatus(const SyncStateInput& in) noexcept {
        if (!in.hasLocalSave) {
            return SyncConflictStatus::NEW_FOR_CONSOLE;
        }

        if (in.hasLocalCrc && in.hasRemoteCrc) {
            if (in.localCrc == in.remoteCrc) {
                return SyncConflictStatus::IN_SYNC;
            }
            if (in.hasLastSyncedCrc) {
                bool localChanged = (in.localCrc != in.lastSyncedCrc);
                bool remoteChanged = (in.remoteCrc != in.lastSyncedCrc);
                if (localChanged && remoteChanged) {
                    return SyncConflictStatus::DIVERGENT_CONFLICT;
                }
                if (remoteChanged && !localChanged) {
                    return SyncConflictStatus::CLOUD_NEWER;
                }
                if (localChanged && !remoteChanged) {
                    return SyncConflictStatus::LOCAL_NEWER;
                }
            }
            if (in.remoteModifiedTime > in.localModifiedTime) {
                return SyncConflictStatus::CLOUD_NEWER;
            }
            if (in.localModifiedTime > in.remoteModifiedTime) {
                return SyncConflictStatus::LOCAL_NEWER;
            }
            return SyncConflictStatus::DIVERGENT_CONFLICT;
        }

        // Fallback legado (arquivos sem appProperties.crc32 no Drive)
        if (in.remoteModifiedTime > in.localModifiedTime) {
            return SyncConflictStatus::CLOUD_NEWER;
        }
        if (in.localModifiedTime > in.remoteModifiedTime) {
            return SyncConflictStatus::LOCAL_NEWER;
        }
        return SyncConflictStatus::IN_SYNC;
    }

    bool shouldSkipUnchangedBackup(
        bool hasLocalCrc,
        u32 localCrc,
        bool hasManifestEntry,
        const Storage::ManifestEntry& manifest,
        bool remoteRootExists
    ) noexcept {
        if (!hasLocalCrc || !hasManifestEntry || !manifest.hasCrc || !remoteRootExists) {
            return false;
        }
        return (localCrc == manifest.lastSyncedCrc32);
    }

    std::vector<std::string> selectSnapshotsToDelete(
        const std::vector<Network::DriveSnapshotVersion>& snapshots,
        int maxSnapshots,
        std::string_view protectedRootFileId,
        std::string_view newlyCreatedSnapshotId
    ) {
        std::vector<std::string> toDelete;
        if (maxSnapshots <= 0 || snapshots.size() <= static_cast<size_t>(maxSnapshots)) {
            return toDelete;
        }

        std::vector<const Network::DriveSnapshotVersion*> ordered;
        ordered.reserve(snapshots.size());
        for (const auto& s : snapshots) {
            if (s.fileId.empty()) continue;
            if (!protectedRootFileId.empty() && s.fileId == protectedRootFileId) continue;
            if (startsWithRootPrefix(s.fileName)) continue;
            ordered.push_back(&s);
        }

        std::sort(ordered.begin(), ordered.end(), [&](const Network::DriveSnapshotVersion* a, const Network::DriveSnapshotVersion* b) {
            bool aNew = (!newlyCreatedSnapshotId.empty() && a->fileId == newlyCreatedSnapshotId);
            bool bNew = (!newlyCreatedSnapshotId.empty() && b->fileId == newlyCreatedSnapshotId);
            if (aNew != bNew) return aNew; // Recém-criado sempre em primeiro
            if (a->timestampUtc != b->timestampUtc) return a->timestampUtc > b->timestampUtc;
            return a->fileId > b->fileId;
        });

        size_t limit = static_cast<size_t>(maxSnapshots);
        if (ordered.size() <= limit) {
            return toDelete;
        }

        for (size_t i = limit; i < ordered.size(); ++i) {
            const auto* snap = ordered[i];
            if (!newlyCreatedSnapshotId.empty() && snap->fileId == newlyCreatedSnapshotId) {
                continue;
            }
            if (!protectedRootFileId.empty() && snap->fileId == protectedRootFileId) {
                continue;
            }
            toDelete.push_back(snap->fileId);
        }

        return toDelete;
    }

} // namespace Core
