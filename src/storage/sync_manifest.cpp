#include "sync_manifest.hpp"
#include "sha256.hpp"
#include "zip_util.hpp"
#include "../utils/atomic_file.hpp"
#include "../utils/json.hpp"
#include <cctype>
#include <cstdio>
#include <cstdlib>

namespace Storage {

    namespace Json = Utils::Json;

    SyncManifest::SyncManifest(std::string manifestPath)
        : m_manifestPath(std::move(manifestPath)) {
        load();
    }

    std::string SyncManifest::makeKey(std::string_view profileUid, u64 titleId) {
        std::string uidUpper = profileUid.empty() ? "DEFAULT" : std::string(profileUid);
        for (char& ch : uidUpper) {
            ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        }
        char tidBuf[24];
        std::snprintf(tidBuf, sizeof(tidBuf), "%016llX", static_cast<unsigned long long>(titleId));
        return uidUpper + "_" + tidBuf;
    }

    bool SyncManifest::load() {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_entries.clear();

        std::string content;
        if (!Utils::AtomicFile::read(m_manifestPath, content, 8U * 1024U * 1024U)) return false;

        return Json::forEachElement(Json::member(content, "entries"), [this](std::string_view obj) {
            auto number = [&](std::string_view key) {
                return std::strtoull(Json::memberText(obj, key).c_str(), nullptr, 10);
            };
            ManifestEntry e;
            e.titleId = std::strtoull(Json::memberText(obj, "title_id").c_str(), nullptr, 16);
            if (e.titleId == 0U) return;
            e.profileUid = Json::memberText(obj, "profile_uid");
            e.lastSyncedDriveId = Json::memberText(obj, "drive_id");
            e.hasCrc = ZipUtil::parseCrc32Hex(Json::memberText(obj, "crc32"), e.lastSyncedCrc32);
            const std::string sha = Json::memberText(obj, "sha256");
            if (Sha256::isValidSha256Hex(sha)) {
                e.lastSyncedSha256 = Sha256::normalizeHexLower(sha);
                e.hasSha256 = true;
            }
            e.lastSyncedModifiedTime = static_cast<std::time_t>(number("modified_time"));
            e.lastUncompressedSize = number("uncompressed_size");
            e.lastZipSize = number("zip_size");
            e.historyPending = Json::memberText(obj, "history_pending") == "true";
            m_entries[makeKey(e.profileUid, e.titleId)] = std::move(e);
        });
    }

    bool SyncManifest::save() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return saveLocked();
    }

    bool SyncManifest::saveLocked() const {
        std::string out = "{\n  \"version\": 1,\n  \"entries\": [\n";
        out.reserve(64U + m_entries.size() * 320U);
        size_t idx = 0;
        for (const auto& [key, e] : m_entries) {
            (void)key;
            char tidHex[24];
            std::snprintf(tidHex, sizeof(tidHex), "%016llX", static_cast<unsigned long long>(e.titleId));
            out += "    {\"profile_uid\": " + Json::quote(e.profileUid) +
                   ", \"title_id\": \"" + tidHex +
                   "\", \"crc32\": \"" + (e.hasCrc ? ZipUtil::formatCrc32Hex(e.lastSyncedCrc32) : "") +
                   "\", \"sha256\": \"" + (e.hasSha256 ? Sha256::normalizeHexLower(e.lastSyncedSha256) : "") +
                   "\", \"drive_id\": " + Json::quote(e.lastSyncedDriveId) +
                   ", \"modified_time\": " + std::to_string(static_cast<long long>(e.lastSyncedModifiedTime)) +
                   ", \"uncompressed_size\": " + std::to_string(e.lastUncompressedSize) +
                   ", \"zip_size\": " + std::to_string(e.lastZipSize) +
                   (e.historyPending ? ", \"history_pending\": true" : "") +
                   (++idx < m_entries.size() ? "},\n" : "}\n");
        }
        out += "  ]\n}\n";
        return Utils::AtomicFile::write(m_manifestPath, out);
    }

    bool SyncManifest::getEntry(std::string_view profileUid, u64 titleId, ManifestEntry& outEntry) const {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_entries.find(makeKey(profileUid, titleId));
        if (it == m_entries.end()) return false;
        outEntry = it->second;
        return true;
    }

    void SyncManifest::upsertEntry(const ManifestEntry& entry) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_entries[makeKey(entry.profileUid, entry.titleId)] = entry;
        saveLocked();
    }

    size_t SyncManifest::entryCount() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_entries.size();
    }

} // namespace Storage
