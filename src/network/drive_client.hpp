#pragma once
#include "../common.hpp"
#include <atomic>
#include <ctime>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Network {

    struct DriveFileInfo {
        std::string id;
        std::string name;
        std::time_t modifiedTime = 0;
        size_t size = 0;
        u64 titleId = 0;
        u32 appCrc32 = 0;
        bool hasAppCrc32 = false;
        std::string appSha256;
        bool hasAppSha256 = false;
        uint64_t appUncompressedSize = 0;
        std::string appSourceDevice;
    };

    struct DriveSnapshotVersion {
        std::string fileId;
        std::string fileName;
        u64 titleId = 0;
        std::string accountUid;
        size_t sizeBytes = 0;
        std::time_t timestampUtc = 0;
        u32 crc32 = 0;
        std::string formattedUtcTime;
    };

    class DriveClient {
    public:
        using ProgressCallback = std::function<void(float progress, size_t currentBytes, size_t totalBytes)>;

        DriveClient();
        ~DriveClient();

        // Configuração e credenciais
        bool loadConfig();
        bool saveConfig();
        bool isConfigured() const noexcept;

        const std::string& getFolderName() const noexcept { return m_folderName; }
        void setFolderName(std::string_view name) {
            if (m_folderName != name) {
                m_folderName = name;
                std::lock_guard<std::mutex> lock(m_mutex);
                m_rootFolderVerified = false;
                m_folderCache.clear();
            }
        }
        const std::string& getClientId() const noexcept { return m_clientId; }
        void setClientId(std::string_view id) { m_clientId = id; }
        const std::string& getClientSecret() const noexcept { return m_clientSecret; }
        void setClientSecret(std::string_view secret) { m_clientSecret = secret; }
        const std::string& getAccessToken() const noexcept { return m_accessToken; }
        const std::string& getRefreshToken() const noexcept { return m_refreshToken; }
        void setAccessToken(std::string_view token) {
            m_accessToken = token;
            m_tokenExpiresAt.store(0, std::memory_order_relaxed);
        }
        void setRefreshToken(std::string_view token) {
            m_refreshToken = token;
            invalidateSessionCaches();
        }
        void setFolderId(std::string_view id) {
            m_folderId = id;
            std::lock_guard<std::mutex> lock(m_mutex);
            m_rootFolderVerified = false;
            m_folderCache.clear();
        }
        void invalidateSessionCaches() noexcept;
        int getMaxSnapshots() const noexcept { return m_maxSnapshots; }
        void setMaxSnapshots(int maxSnapshots) noexcept { m_maxSnapshots = (maxSnapshots < 0) ? 0 : maxSnapshots; }
        int getMaxWeeklySnapshots() const noexcept { return m_maxWeeklySnapshots; }
        void setMaxWeeklySnapshots(int maxWeekly) noexcept { m_maxWeeklySnapshots = (maxWeekly < 0) ? 0 : maxWeekly; }
        bool isDryRunEnabled() const noexcept { return m_dryRun; }
        void setDryRunEnabled(bool dryRun) noexcept { m_dryRun = dryRun; }
        double getMaxSizeDropRatio() const noexcept { return m_maxSizeDropRatio; }
        void setMaxSizeDropRatio(double ratio) noexcept {
            m_maxSizeDropRatio = (ratio < 0.0) ? 0.0 : (ratio > 1.0 ? 1.0 : ratio);
        }
        bool isForceUploadEnabled() const noexcept { return m_forceUpload; }
        void setForceUploadEnabled(bool force) noexcept { m_forceUpload = force; }

        // Teste de conectividade com a API
        bool testConnection(std::string* outError = nullptr);

        // Renovação automática de access token (com cache de expiração em sessão)
        bool refreshAccessToken(
            std::string* outError = nullptr,
            const std::atomic<bool>* cancelToken = nullptr,
            bool forceRefresh = false
        );

        // Navegação de pastas no Google Drive
        std::string ensureFolderExists(
            std::string_view folderName,
            const std::atomic<bool>* cancelToken = nullptr
        );
        std::string ensureSubFolderExists(
            std::string_view folderName,
            std::string_view parentFolderId,
            const std::atomic<bool>* cancelToken = nullptr
        );

        // Upload em Lockstep: Raiz Mutável (POST/PATCH) e Snapshot Append-Only Imutável
        bool uploadSaveLockstep(
            u64 titleId,
            std::string_view accountUid,
            std::string_view zipFilePath,
            u32 crc32,
            std::time_t timestampUtc,
            const std::atomic<bool>* cancelToken = nullptr,
            ProgressCallback onProgress = nullptr,
            std::string* outError = nullptr,
            uint64_t uncompressedSize = 0,
            std::string* outRootFileId = nullptr,
            std::string* outSnapshotFileId = nullptr,
            std::string_view sha256Hex = ""
        );

        // Remove arquivo ou snapshot excedente no Google Drive (Garbage Collection)
        bool deleteFile(
            std::string_view fileId,
            const std::atomic<bool>* cancelToken = nullptr
        );

        // Move arquivo excedente para a lixeira do Google Drive (PATCH {"trashed": true})
        bool trashFile(
            std::string_view fileId,
            const std::atomic<bool>* cancelToken = nullptr
        );

        // Download de arquivo do Google Drive em blocos de 32 KB com checagem de cancelamento
        bool downloadFile(
            std::string_view fileId,
            std::string_view destinationPath,
            const std::atomic<bool>* cancelToken = nullptr,
            ProgressCallback onProgress = nullptr,
            std::string* outError = nullptr
        );

        // Listagem de saves para restauração
        std::vector<DriveFileInfo> listDriveSaves(
            std::string* outError = nullptr,
            const std::atomic<bool>* cancelToken = nullptr
        );

        // Listagem de histórico versionado para gerenciamento por jogo
        std::vector<DriveSnapshotVersion> listGameVersions(
            u64 titleId,
            std::string_view accountUid,
            std::string* outError = nullptr,
            const std::atomic<bool>* cancelToken = nullptr
        );

        // Busca arquivo na pasta (incluindo recuperação automática da lixeira via PATCH)
        std::string findFileInFolder(
            std::string_view fileName,
            std::string_view parentFolderId,
            const std::atomic<bool>* cancelToken = nullptr
        );

        // Requisições HTTP base padronizadas e protegidas contra congelamento
        std::string httpGet(
            std::string_view url,
            std::string_view bearerToken = "",
            const std::atomic<bool>* cancelToken = nullptr
        );
        std::string httpPost(
            std::string_view url,
            std::string_view postData,
            std::string_view bearerToken = "",
            const std::atomic<bool>* cancelToken = nullptr
        );
        std::string httpPatch(
            std::string_view url,
            std::string_view patchJson,
            std::string_view bearerToken = "",
            const std::atomic<bool>* cancelToken = nullptr
        );
        bool httpDelete(
            std::string_view url,
            std::string_view bearerToken = "",
            const std::atomic<bool>* cancelToken = nullptr
        );

        // Utilitários JSON e URL
        static std::string extractJsonString(std::string_view json, std::string_view key);
        static std::string extractNextPageToken(std::string_view json);
        static std::vector<DriveFileInfo> parseDriveFilesListResponse(std::string_view json);
        static std::string urlEncode(std::string_view value);

    private:
        CURL* acquireReusableEasyHandle();

        std::mutex m_mutex;
        std::mutex m_curlMutex;
        Core::UniqueCurl m_easyHandle;
        std::atomic<std::time_t> m_tokenExpiresAt{0};
        bool m_rootFolderVerified = false;
        std::unordered_map<std::string, std::string> m_folderCache;
        std::string m_folderName;
        std::string m_folderId;
        std::string m_clientId;
        std::string m_clientSecret;
        std::string m_accessToken;
        std::string m_refreshToken;
        std::string m_configFilePath;
        int m_maxSnapshots = 5;
        int m_maxWeeklySnapshots = 8;
        bool m_dryRun = false;
        double m_maxSizeDropRatio = 0.30;
        bool m_forceUpload = false;

        void applyEnvironmentOverrides();

        // Executa requisição curl configurando timeouts e callback de cancelamento
        CURLcode executeCurlRequest(
            CURL* curl,
            std::string* outResponse,
            const std::atomic<bool>* cancelToken
        );
    };

} // namespace Network
