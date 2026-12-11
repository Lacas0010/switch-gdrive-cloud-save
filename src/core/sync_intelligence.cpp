#include "sync_intelligence.hpp"
#include "../storage/sha256.hpp"
#include <algorithm>
#include <cstdio>
#include <ctime>
#include <set>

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
                char msgBuf[256];
                double dropPct = drop * 100.0;
                double limitPct = threshold * 100.0;
                if (!in.forceUpload) {
                    std::snprintf(
                        msgBuf,
                        sizeof(msgBuf),
                        "ALERTA: Queda brusca de tamanho (%.1f%% menor: %llu -> %llu bytes, limite %.0f%%). Upload bloqueado; use --force se intencional.",
                        dropPct,
                        static_cast<unsigned long long>(in.lastValidSizeBytes),
                        static_cast<unsigned long long>(in.localUncompressedBytes),
                        limitPct
                    );
                    res.decision = UploadGuardDecision::BLOCK_SIZE_DROP;
                    res.reason = msgBuf;
                    return res;
                }
                std::snprintf(
                    msgBuf,
                    sizeof(msgBuf),
                    "Aviso: redução de tamanho de %.1f%% (%llu -> %llu bytes) permitida por --force.",
                    dropPct,
                    static_cast<unsigned long long>(in.lastValidSizeBytes),
                    static_cast<unsigned long long>(in.localUncompressedBytes)
                );
                res.decision = UploadGuardDecision::ALLOW_UPLOAD;
                res.sizeDropWarningForced = true;
                res.reason = msgBuf;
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

        int isoYear = thuTm.tm_year + 1900;
        int isoWeek = (thuTm.tm_yday / 7) + 1;

        char buf[16];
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
