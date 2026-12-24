#include "sync_intelligence.hpp"
#include "../storage/sha256.hpp"
#include <algorithm>
#include <cstdio>
#include <ctime>
#include <map>
#include <set>
#include <utility>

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

    UploadGuardResult evaluateUploadGuard(const UploadGuardInput& in) {
        UploadGuardResult res;

        if (in.localFileCount == 0 || in.localUncompressedBytes == 0) {
            res.decision = UploadGuardDecision::BLOCK_EMPTY_SAVE;
            res.reason = "Save local vazio (0 bytes ou sem arquivos); upload bloqueado para proteger o backup na nuvem.";
            return res;
        }

        if (in.checkZip && (!in.zipIntegrityOk || in.zipSizeBytes == 0)) {
            res.decision = UploadGuardDecision::BLOCK_CORRUPT_ZIP;
            res.reason = in.zipErrorDetail.empty()
                ? "Falha na validação de integridade do ZIP; upload abortado sem modificar o Drive."
                : ("ZIP corrompido: " + in.zipErrorDetail);
            return res;
        }

        if (!in.forceUpload &&
            in.remoteRootExists &&
            in.hasLocalSha256 &&
            in.hasLastValidSha256 &&
            Storage::Sha256::isValidSha256Hex(in.localSha256) &&
            Storage::Sha256::isValidSha256Hex(in.lastValidSha256)) {
            if (Storage::Sha256::normalizeHexLower(in.localSha256) ==
                Storage::Sha256::normalizeHexLower(in.lastValidSha256)) {
                res.decision = UploadGuardDecision::SKIP_UNCHANGED_SHA256;
                res.reason = "Save sem alterações (SHA-256 idêntico); upload ignorado sem escrita na API.";
                return res;
            }
        }

        if (in.lastValidSizeBytes > 0 && in.localUncompressedBytes < in.lastValidSizeBytes) {
            double drop = static_cast<double>(in.lastValidSizeBytes - in.localUncompressedBytes) /
                          static_cast<double>(in.lastValidSizeBytes);
            double threshold = std::clamp(in.maxSizeDropRatio, 0.0, 1.0);
            res.dropRatio = drop;
            if (drop > threshold) {
                const int dropTenths = static_cast<int>(std::clamp(drop * 1000.0 + 0.5, 0.0, 1000.0));
                const int limitInt = static_cast<int>(std::clamp(threshold * 100.0 + 0.5, 0.0, 100.0));
                std::string pctStr = std::to_string(dropTenths / 10) + "." + std::to_string(dropTenths % 10);
                std::string bytesRange = std::to_string(static_cast<unsigned long long>(in.lastValidSizeBytes)) +
                                         " -> " +
                                         std::to_string(static_cast<unsigned long long>(in.localUncompressedBytes)) +
                                         " bytes";
                if (!in.forceUpload) {
                    res.decision = UploadGuardDecision::BLOCK_SIZE_DROP;
                    res.reason = "ALERTA: Queda brusca de tamanho (" + pctStr + "% menor: " + bytesRange +
                                 ", limite " + std::to_string(limitInt) +
                                 "%). Envio bloqueado para proteger a nuvem.";
                    return res;
                }
                res.decision = UploadGuardDecision::ALLOW_UPLOAD;
                res.sizeDropWarningForced = true;
                res.reason = "Aviso: redução de tamanho de " + pctStr + "% (" + bytesRange +
                             ") confirmada pelo usuário.";
                return res;
            }
        }

        res.decision = UploadGuardDecision::ALLOW_UPLOAD;
        return res;
    }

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

    BulkRestoreDecision decideBulkRestore(const BulkRestoreInput& in) noexcept {
        if (!in.localExists || in.localEmpty) return BulkRestoreDecision::RESTORE;
        if (!in.hasLocalCrc) return BulkRestoreDecision::UNREADABLE;
        if (in.hasRemoteCrc && in.localCrc == in.remoteCrc) return BulkRestoreDecision::IN_SYNC;
        const bool localIsBackedUp = in.hasLastSyncedCrc && in.localCrc == in.lastSyncedCrc;
        return (localIsBackedUp && in.hasRemoteCrc) ? BulkRestoreDecision::RESTORE : BulkRestoreDecision::KEEP_LOCAL;
    }

    std::vector<RestoreTarget> selectRestoreTargets(
        const std::vector<Network::DriveFileInfo>& files,
        const AccountUid& activeUid
    ) {
        const std::string activeOwner = Storage::formatUid(activeUid);
        std::map<std::pair<u64, std::string>, const Network::DriveFileInfo*> newest;
        std::set<u64> hasOwn;
        for (const auto& f : files) {
            if (f.titleId == 0U) continue;
            if (f.owner == activeOwner) hasOwn.insert(f.titleId);
            const Network::DriveFileInfo*& slot = newest[{f.titleId, f.owner}];
            if (!slot || f.modifiedTime > slot->modifiedTime) slot = &f;
        }

        std::vector<RestoreTarget> out;
        out.reserve(newest.size());
        for (const auto& [id, file] : newest) {
            RestoreTarget t;
            t.key.titleId = id.first;
            if (id.second == Storage::kDeviceOwner) {
                t.key.kind = Storage::SaveKind::DEVICE;
            } else {
                t.key.uid = activeUid;
                if (id.second != activeOwner) {
                    if (hasOwn.count(id.first) != 0U) continue;
                    t.source = id.second.empty() ? RestoreSource::LEGACY : RestoreSource::OTHER_PROFILE;
                }
            }
            t.file = *file;
            out.push_back(std::move(t));
        }
        std::sort(out.begin(), out.end(), [](const RestoreTarget& a, const RestoreTarget& b) {
            return a.file.modifiedTime > b.file.modifiedTime;
        });
        return out;
    }

    std::string computeIsoWeekKey(std::time_t timestampUtc) {
        if (timestampUtc <= 0) {
            return "0000-W00";
        }

        auto toUtcTm = [](std::time_t ts, std::tm& outTm) -> bool {
#if defined(_WIN32)
            return gmtime_s(&outTm, &ts) == 0;
#else
            return gmtime_r(&ts, &outTm) != nullptr;
#endif
        };

        std::tm ti{};
        if (!toUtcTm(timestampUtc, ti)) {
            return "0000-W00";
        }

        int dow = (ti.tm_wday == 0) ? 7 : ti.tm_wday;
        std::time_t thuTs = timestampUtc + static_cast<std::time_t>(4 - dow) * static_cast<std::time_t>(86400);
        std::tm thuTm{};
        if (!toUtcTm(thuTs, thuTm)) {
            return "0000-W00";
        }

        int isoYear = std::clamp(thuTm.tm_year + 1900, 0, 9999);
        int isoWeek = std::clamp((thuTm.tm_yday / 7) + 1, 1, 53);

        char buf[32];
        std::snprintf(buf, sizeof(buf), "%04d-W%02d", isoYear, isoWeek);
        return std::string(buf);
    }

    RetentionPlan planSnapshotRetention(
        const std::vector<Network::DriveSnapshotVersion>& snapshots,
        const RetentionPolicy& policy,
        std::string_view protectedRootFileId,
        std::string_view newlyCreatedSnapshotId
    ) {
        RetentionPlan plan;

        if (!policy.uploadSucceeded) {
            plan.abortedDueToUploadFailure = true;
            for (const auto& s : snapshots) {
                if (s.fileId.empty()) continue;
                RetentionDecision d;
                d.fileId = s.fileId;
                d.fileName = s.fileName;
                d.titleId = s.titleId;
                d.timestampUtc = s.timestampUtc;
                d.isoWeek = computeIsoWeekKey(s.timestampUtc);
                d.action = RetentionAction::KEEP;
                d.rule = "upload_failed_guard";
                plan.kept.push_back(std::move(d));
            }
            return plan;
        }

        std::vector<const Network::DriveSnapshotVersion*> ordered;
        ordered.reserve(snapshots.size());

        for (const auto& s : snapshots) {
            if (s.fileId.empty()) continue;
            bool isProtectedRoot = (!protectedRootFileId.empty() && s.fileId == protectedRootFileId) ||
                                   startsWithRootPrefix(s.fileName);
            if (isProtectedRoot) {
                RetentionDecision d;
                d.fileId = s.fileId;
                d.fileName = s.fileName;
                d.titleId = s.titleId;
                d.timestampUtc = s.timestampUtc;
                d.isoWeek = computeIsoWeekKey(s.timestampUtc);
                d.action = RetentionAction::KEEP;
                d.rule = "protected_root";
                plan.kept.push_back(std::move(d));
                continue;
            }
            ordered.push_back(&s);
        }

        std::sort(ordered.begin(), ordered.end(), [&](const Network::DriveSnapshotVersion* a, const Network::DriveSnapshotVersion* b) {
            bool aNew = (!newlyCreatedSnapshotId.empty() && a->fileId == newlyCreatedSnapshotId);
            bool bNew = (!newlyCreatedSnapshotId.empty() && b->fileId == newlyCreatedSnapshotId);
            if (aNew != bNew) return aNew;
            if (a->timestampUtc != b->timestampUtc) return a->timestampUtc > b->timestampUtc;
            return a->fileId > b->fileId;
        });

        size_t effectiveRecent = static_cast<size_t>(std::max(1, policy.keepRecentCount));
        size_t maxWeekly = (policy.keepWeeklyCount > 0) ? static_cast<size_t>(policy.keepWeeklyCount) : 0U;
        std::set<std::string> coveredIsoWeeks;
        size_t recentKept = 0;
        size_t weeklyKept = 0;

        for (const auto* snap : ordered) {
            RetentionDecision d;
            d.fileId = snap->fileId;
            d.fileName = snap->fileName;
            d.titleId = snap->titleId;
            d.timestampUtc = snap->timestampUtc;
            d.isoWeek = computeIsoWeekKey(snap->timestampUtc);

            bool isNew = (!newlyCreatedSnapshotId.empty() && snap->fileId == newlyCreatedSnapshotId);

            if (recentKept < effectiveRecent) {
                d.action = RetentionAction::KEEP;
                if (policy.keepRecentCount <= 0 && recentKept == 0) {
                    d.rule = "last_remaining_guard";
                } else {
                    d.rule = "recent_top" + std::to_string(policy.keepRecentCount);
                }
                ++recentKept;
                if (!d.isoWeek.empty() && d.isoWeek != "0000-W00") {
                    coveredIsoWeeks.insert(d.isoWeek);
                }
                plan.kept.push_back(std::move(d));
            } else if (isNew) {
                d.action = RetentionAction::KEEP;
                d.rule = "protected_new";
                if (!d.isoWeek.empty() && d.isoWeek != "0000-W00") {
                    coveredIsoWeeks.insert(d.isoWeek);
                }
                plan.kept.push_back(std::move(d));
            } else if (maxWeekly > 0 &&
                       weeklyKept < maxWeekly &&
                       !d.isoWeek.empty() &&
                       d.isoWeek != "0000-W00" &&
                       coveredIsoWeeks.find(d.isoWeek) == coveredIsoWeeks.end()) {
                d.action = RetentionAction::KEEP;
                d.rule = "weekly_snapshot";
                coveredIsoWeeks.insert(d.isoWeek);
                ++weeklyKept;
                plan.kept.push_back(std::move(d));
            } else {
                d.action = RetentionAction::REMOVE;
                d.rule = "expired_excess";
                plan.toRemove.push_back(std::move(d));
            }
        }

        return plan;
    }

} // namespace Core
