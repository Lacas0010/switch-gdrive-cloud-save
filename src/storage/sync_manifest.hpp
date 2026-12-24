#pragma once
#include "../common.hpp"
#include "../utils/app_paths.hpp"
#include <cstdint>
#include <ctime>
#include <map>
#include <mutex>
#include <string>
#include <string_view>

namespace Storage {

    struct ManifestEntry {
        std::string profileUid;
        u64 titleId = 0;
        u32 lastSyncedCrc32 = 0;
        bool hasCrc = false;
        std::string lastSyncedSha256;
        bool hasSha256 = false;
        std::string lastSyncedDriveId;
        std::time_t lastSyncedModifiedTime = 0;
        uint64_t lastUncompressedSize = 0;
        uint64_t lastZipSize = 0;
        bool historyPending = false; // O principal foi enviado, mas a cópia no histórico falhou
    };

    class SyncManifest {
    public:
        explicit SyncManifest(std::string manifestPath = Utils::AppPaths::file("manifest.json"));
        ~SyncManifest() = default;

        bool load();
        bool save() const;

        bool getEntry(std::string_view profileUid, u64 titleId, ManifestEntry& outEntry) const;
        void upsertEntry(const ManifestEntry& entry);
        size_t entryCount() const;

        static std::string makeKey(std::string_view profileUid, u64 titleId);

    private:
        bool saveLocked() const;

        mutable std::mutex m_mutex;
        std::string m_manifestPath;
        std::map<std::string, ManifestEntry> m_entries;
    };

} // namespace Storage
