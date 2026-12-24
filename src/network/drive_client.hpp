#pragma once
#include "../common.hpp"
#include "http_transport.hpp"
#include <atomic>
#include <ctime>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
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
        std::string owner; // UID do perfil (32 hex) ou "DEVICE". Vazio nos arquivos antigos (save_<TID>.zip), que não identificam o perfil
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

    struct SaveUpload {
        u64 titleId = 0;
        std::string owner;
        std::string zipPath;
        u32 crc32 = 0;
        std::string sha256Hex;
        uint64_t uncompressedSize = 0;
        std::time_t timestampUtc = 0;
    };

    struct SaveUploadResult {
        bool rootUploaded = false;    // Arquivo principal atualizado
        bool historyUploaded = false; // Versão correspondente guardada no histórico
        std::string rootFileId;
        std::string snapshotFileId;
        std::string errorMessage;

        bool success() const noexcept { return rootUploaded && historyUploaded; }
    };

    class DriveClient {
    public:
        using ProgressCallback = HttpProgressFn;

        explicit DriveClient(std::unique_ptr<IHttpTransport> transport = makeCurlTransport());
        ~DriveClient() = default;

        // Configuração e credenciais
        bool loadConfig();
        bool saveConfig();
        bool isConfigured() const;

        const std::string& getFolderName() const noexcept { return m_folderName; }
        const std::string& getClientId() const noexcept { return m_clientId; }
        const std::string& getClientSecret() const noexcept { return m_clientSecret; }

        // Grava os tokens de um novo pareamento
        void setCredentials(std::string_view accessToken, std::string_view refreshToken);

        int getMaxSnapshots() const noexcept { return m_maxSnapshots; }
        int getMaxWeeklySnapshots() const noexcept { return m_maxWeeklySnapshots; }
        bool isDryRunEnabled() const noexcept { return m_dryRun; }
        void setDryRunEnabled(bool dryRun) noexcept { m_dryRun = dryRun; }
        double getMaxSizeDropRatio() const noexcept { return m_maxSizeDropRatio; }
        bool isForceUploadEnabled() const noexcept { return m_forceUpload; }
        void setForceUploadEnabled(bool force) noexcept { m_forceUpload = force; }

        // Teste de conectividade com a API
        bool testConnection(std::string* outError = nullptr, const std::atomic<bool>* cancelToken = nullptr);

        // Renovação automática de access token (com cache de expiração em sessão)
        bool refreshAccessToken(
            std::string* outError = nullptr,
            const std::atomic<bool>* cancelToken = nullptr,
            bool forceRefresh = false
        );

        // Atualiza Switch Saves/save_<TID>_<dono>.zip e guarda a mesma versão em <TID>/<dono>/
        SaveUploadResult uploadSave(
            const SaveUpload& upload,
            const std::atomic<bool>* cancelToken = nullptr,
            ProgressCallback onProgress = nullptr
        );

        // Move arquivo excedente para a lixeira do Google Drive
        bool trashFile(std::string_view fileId, const std::atomic<bool>* cancelToken = nullptr);

        // Download em streaming direto para o cartão SD
        bool downloadFile(
            std::string_view fileId,
            std::string_view destinationPath,
            const std::atomic<bool>* cancelToken = nullptr,
            ProgressCallback onProgress = nullptr,
            std::string* outError = nullptr
        );

        // As listagens retornam false em qualquer falha: nunca uma lista parcial ou vazia por erro.
        // Pasta inexistente é uma lista vazia válida; consultar não cria pastas.
        bool listDriveSaves(
            std::vector<DriveFileInfo>& out,
            std::string* outError = nullptr,
            const std::atomic<bool>* cancelToken = nullptr
        );
        bool listGameVersions(
            u64 titleId,
            std::string_view owner,
            std::vector<DriveSnapshotVersion>& out,
            std::string* outError = nullptr,
            const std::atomic<bool>* cancelToken = nullptr
        );

        // POST de formulário para os endpoints OAuth (sem token)
        HttpResponse postForm(std::string_view url, std::string body, const std::atomic<bool>* cancelToken = nullptr);

        void sleepMs(int ms) { m_transport->sleepMs(ms); }

        static std::string extractNextPageToken(std::string_view json);
        static std::vector<DriveFileInfo> parseDriveFilesListResponse(std::string_view json);
        static std::string rootFileName(u64 titleId, std::string_view owner);
        static std::string urlEncode(std::string_view value);

    private:
        enum class Lookup { FOUND, NOT_FOUND, FAILED };

        void applyEnvironmentOverrides();
        bool saveConfigLocked();
        std::string accessToken() const;
        void forgetFolders();

        // Requisição autenticada: renova o token em 401 e repete falhas passageiras quando é seguro repetir
        HttpResponse api(HttpRequest request, const std::atomic<bool>* cancelToken);
        HttpResponse apiJson(std::string method, std::string url, std::string json, const std::atomic<bool>* cancelToken);

        Lookup findByName(std::string_view name, std::string_view parentId, bool folder, bool trashed,
                          std::string& outId, std::string* outError, const std::atomic<bool>* cancelToken);
        bool restoreFromTrash(std::string_view fileId, std::string* outError, const std::atomic<bool>* cancelToken);
        Lookup resolveRootFolder(bool create, std::string& outId, std::string* outError, const std::atomic<bool>* cancelToken);
        Lookup resolveSubFolder(std::string_view name, std::string_view parentId, bool create,
                                std::string& outId, std::string* outError, const std::atomic<bool>* cancelToken);
        bool createFolder(std::string_view name, std::string_view parentId, std::string& outId,
                          std::string* outError, const std::atomic<bool>* cancelToken);
        bool listFolder(std::string_view folderId, std::string_view orderBy, std::vector<DriveFileInfo>& out,
                        std::string* outError, const std::atomic<bool>* cancelToken);
        bool sendFile(const std::string& zipPath, std::string_view existingId, const std::string& metadataJson,
                      const ProgressCallback& onProgress, std::string& outId, std::string& outError,
                      const std::atomic<bool>* cancelToken);

        std::unique_ptr<IHttpTransport> m_transport;

        mutable std::mutex m_mutex; // Protege tokens, pastas e campos do config.json
        std::mutex m_refreshMutex;  // Uma renovação de token por vez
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
        std::vector<std::pair<std::string, std::string>> m_configFields; // Conteúdo original, inclusive campos desconhecidos
        bool m_configUnreadable = false;

        int m_maxSnapshots = 5;
        int m_maxWeeklySnapshots = 8;
        bool m_dryRun = false;
        double m_maxSizeDropRatio = 0.30;
        bool m_forceUpload = false;
    };

} // namespace Network
