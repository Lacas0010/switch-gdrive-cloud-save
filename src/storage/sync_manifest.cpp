#include "sync_manifest.hpp"
#include "sha256.hpp"
#include "zip_util.hpp"
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#if defined(_WIN32)
#include <direct.h>
#define MKDIR_SM(p) _mkdir(p)
#else
#include <sys/stat.h>
#define MKDIR_SM(p) mkdir(p, 0777)
#endif

namespace Storage {

    namespace {
        void ensureParentDirs(const std::string& filePath) {
            for (size_t i = 0; i < filePath.size(); ++i) {
                if (filePath[i] == '/' || filePath[i] == '\\') {
                    if (i > 0 && filePath[i - 1] != ':') {
                        std::string sub = filePath.substr(0, i);
                        MKDIR_SM(sub.c_str());
                    }
                }
            }
        }

        bool extractJsonStringValue(std::string_view obj, std::string_view key, std::string& outVal) {
            outVal.clear();
            std::string pattern = "\"" + std::string(key) + "\"";
            size_t pos = obj.find(pattern);
            if (pos == std::string_view::npos) return false;
            size_t colon = obj.find(':', pos + pattern.size());
            if (colon == std::string_view::npos) return false;
            size_t start = obj.find_first_not_of(" \t\r\n", colon + 1);
            if (start == std::string_view::npos || obj[start] != '"') return false;
            size_t p = start + 1;
            while (p < obj.size()) {
                char c = obj[p++];
                if (c == '\\' && p < obj.size()) {
                    outVal.push_back(obj[p++]);
                } else if (c == '"') {
                    return true;
                } else {
                    outVal.push_back(c);
                }
            }
            outVal.clear();
            return false;
        }

        bool extractJsonInt64Value(std::string_view obj, std::string_view key, int64_t& outVal) {
            std::string pattern = "\"" + std::string(key) + "\"";
            size_t pos = obj.find(pattern);
            if (pos == std::string_view::npos) return false;
            size_t colon = obj.find(':', pos + pattern.size());
            if (colon == std::string_view::npos) return false;
            size_t start = obj.find_first_not_of(" \t\r\n", colon + 1);
            if (start == std::string_view::npos) return false;
            if (obj[start] == '"') ++start;

            char* endPtr = nullptr;
            std::string numStr(obj.substr(start, std::min<size_t>(32, obj.size() - start)));
            long long parsed = std::strtoll(numStr.c_str(), &endPtr, 10);
            if (endPtr == numStr.c_str()) return false;
            outVal = static_cast<int64_t>(parsed);
            return true;
        }

        bool extractJsonUint64Value(std::string_view obj, std::string_view key, uint64_t& outVal) {
            std::string pattern = "\"" + std::string(key) + "\"";
            size_t pos = obj.find(pattern);
            if (pos == std::string_view::npos) return false;
            size_t colon = obj.find(':', pos + pattern.size());
            if (colon == std::string_view::npos) return false;
            size_t start = obj.find_first_not_of(" \t\r\n", colon + 1);
            if (start == std::string_view::npos) return false;
            if (obj[start] == '"') ++start;
            if (start >= obj.size() || !std::isdigit(static_cast<unsigned char>(obj[start]))) return false;

            char* endPtr = nullptr;
            std::string numStr(obj.substr(start, std::min<size_t>(32, obj.size() - start)));
            unsigned long long parsed = std::strtoull(numStr.c_str(), &endPtr, 10);
            if (endPtr == numStr.c_str()) return false;
            outVal = static_cast<uint64_t>(parsed);
            return true;
        }
    } // namespace

    SyncManifest::SyncManifest(std::string manifestPath)
        : m_manifestPath(std::move(manifestPath)) {
        load();
    }

    std::string SyncManifest::makeKey(std::string_view profileUid, u64 titleId) {
        char buf[128];
        std::string uidUpper = profileUid.empty() ? "DEFAULT" : std::string(profileUid);
        for (char& ch : uidUpper) {
            ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        }
        std::snprintf(
            buf,
            sizeof(buf),
            "%s_%016llX",
            uidUpper.c_str(),
            static_cast<unsigned long long>(titleId)
        );
        return std::string(buf);
    }

    std::string SyncManifest::jsonEscape(std::string_view s) {
        std::string out;
        out.reserve(s.size());
        for (char c : s) {
            if (c == '"' || c == '\\') {
                out.push_back('\\');
                out.push_back(c);
            } else if (static_cast<unsigned char>(c) >= 0x20U) {
                out.push_back(c);
            }
        }
        return out;
    }

    bool SyncManifest::load() {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_entries.clear();

        auto fp = Core::openFile(m_manifestPath.c_str(), "rb");
        if (!fp) return false;

        if (std::fseek(fp.get(), 0, SEEK_END) != 0) return false;
        long rawSz = std::ftell(fp.get());
        if (rawSz <= 0 || rawSz > 8L * 1024L * 1024L) return false;
        std::fseek(fp.get(), 0, SEEK_SET);

        std::string content(static_cast<size_t>(rawSz), '\0');
        if (std::fread(content.data(), 1, static_cast<size_t>(rawSz), fp.get()) != static_cast<size_t>(rawSz)) {
            return false;
        }

        size_t entriesPos = content.find("\"entries\"");
        if (entriesPos == std::string::npos) {
            return false;
        }
        size_t arrStart = content.find('[', entriesPos);
        size_t arrEnd = (arrStart != std::string::npos) ? content.rfind(']') : std::string::npos;
        if (arrStart == std::string::npos || arrEnd == std::string::npos || arrEnd <= arrStart) {
            return false;
        }

        size_t pos = arrStart + 1;
        while (pos < arrEnd) {
            size_t objStart = content.find('{', pos);
            if (objStart == std::string::npos || objStart >= arrEnd) break;
            size_t objEnd = content.find('}', objStart);
            if (objEnd == std::string::npos || objEnd > arrEnd) break;

            std::string_view obj(content.data() + objStart, objEnd - objStart + 1);
            ManifestEntry e;
            std::string tidStr;
            std::string crcStr;
            std::string shaStr;
            int64_t modTime = 0;

            extractJsonStringValue(obj, "profile_uid", e.profileUid);
            extractJsonStringValue(obj, "drive_id", e.lastSyncedDriveId);

            if (extractJsonStringValue(obj, "title_id", tidStr) && !tidStr.empty()) {
                e.titleId = static_cast<u64>(std::strtoull(tidStr.c_str(), nullptr, 16));
            }
            if (extractJsonStringValue(obj, "crc32", crcStr) && !crcStr.empty()) {
                u32 parsedCrc = 0;
                if (ZipUtil::parseCrc32Hex(crcStr, parsedCrc)) {
                    e.lastSyncedCrc32 = parsedCrc;
                    e.hasCrc = true;
                }
            }
            if (extractJsonStringValue(obj, "sha256", shaStr) && Sha256::isValidSha256Hex(shaStr)) {
                e.lastSyncedSha256 = Sha256::normalizeHexLower(shaStr);
                e.hasSha256 = true;
            }
            if (extractJsonInt64Value(obj, "modified_time", modTime) && modTime > 0) {
                e.lastSyncedModifiedTime = static_cast<std::time_t>(modTime);
            }
            extractJsonUint64Value(obj, "uncompressed_size", e.lastUncompressedSize);
            extractJsonUint64Value(obj, "zip_size", e.lastZipSize);

            if (e.titleId != 0) {
                m_entries[makeKey(e.profileUid, e.titleId)] = std::move(e);
            }
            pos = objEnd + 1;
        }
        return true;
    }

    bool SyncManifest::save() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return saveLocked();
    }

    bool SyncManifest::saveLocked() const {
        ensureParentDirs(m_manifestPath);
        std::string tmpPath = m_manifestPath + ".tmp";
        std::string bakPath = m_manifestPath + ".bak";
        std::remove(tmpPath.c_str());

        {
            auto fp = Core::openFile(tmpPath.c_str(), "wb");
            if (!fp) return false;

            std::fprintf(fp.get(), "{\n  \"version\": 1,\n  \"entries\": [\n");
            size_t idx = 0;
            for (const auto& [key, entry] : m_entries) {
                (void)key;
                char tidHex[32];
                std::snprintf(tidHex, sizeof(tidHex), "%016llX", static_cast<unsigned long long>(entry.titleId));
                std::string crcHex = entry.hasCrc ? ZipUtil::formatCrc32Hex(entry.lastSyncedCrc32) : "";
                std::string shaHex = entry.hasSha256 ? Sha256::normalizeHexLower(entry.lastSyncedSha256) : "";
                std::fprintf(
                    fp.get(),
                    "    {\"profile_uid\": \"%s\", \"title_id\": \"%s\", \"crc32\": \"%s\", \"sha256\": \"%s\", "
                    "\"drive_id\": \"%s\", \"modified_time\": %lld, \"uncompressed_size\": %llu, \"zip_size\": %llu}%s\n",
                    jsonEscape(entry.profileUid).c_str(),
                    tidHex,
                    crcHex.c_str(),
                    shaHex.c_str(),
                    jsonEscape(entry.lastSyncedDriveId).c_str(),
                    static_cast<long long>(entry.lastSyncedModifiedTime),
                    static_cast<unsigned long long>(entry.lastUncompressedSize),
                    static_cast<unsigned long long>(entry.lastZipSize),
                    (idx + 1 < m_entries.size() ? "," : "")
                );
                ++idx;
            }
            std::fprintf(fp.get(), "  ]\n}\n");
            if (std::fflush(fp.get()) != 0) {
                return false;
            }
        }

        std::remove(bakPath.c_str());
        bool movedOrigToBak = (std::rename(m_manifestPath.c_str(), bakPath.c_str()) == 0);
        if (std::rename(tmpPath.c_str(), m_manifestPath.c_str()) != 0) {
            std::remove(tmpPath.c_str());
            if (movedOrigToBak) {
                std::rename(bakPath.c_str(), m_manifestPath.c_str());
            }
            return false;
        }
        std::remove(bakPath.c_str());
        return true;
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
