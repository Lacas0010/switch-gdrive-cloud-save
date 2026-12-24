#pragma once
#include "../common.hpp"
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>

namespace Network {

    struct SemVer {
        int major = 0;
        int minor = 0;
        int patch = 0;
        bool valid = false;
    };

    struct ReleaseInfo {
        std::string tagName;
        std::string htmlUrl;
        std::string releaseNotes;
        std::string assetName;
        std::string downloadUrl;
        uint64_t assetSize = 0;
        std::string checksumAssetName;
        std::string checksumDownloadUrl;
        uint64_t checksumAssetSize = 0;
        bool draft = false;
        bool prerelease = false;
        bool valid = false;
    };

    enum class UpdateState {
        IDLE,
        CHECKING,
        UPDATE_AVAILABLE,
        UP_TO_DATE,
        DOWNLOADING,
        VALIDATING,
        APPLYING,
        READY_TO_RELOAD,
        COMPLETED_MANUAL_RESTART,
        CANCELLED,
        FAILED
    };

    struct UpdateProgress {
        UpdateState state = UpdateState::IDLE;
        bool checkWasManual = false;
        uint64_t bytesDownloaded = 0;
        uint64_t totalBytes = 0;
        std::string statusDetail;
        std::string errorMessage;
        ReleaseInfo release;
    };

    class Updater {
    public:
        explicit Updater(
            std::string targetNroPath,
            std::string currentVersion = Core::kAppVersion
        );
        ~Updater();

        Updater(const Updater&) = delete;
        Updater& operator=(const Updater&) = delete;

        // Inicia checagem assíncrona em /releases/latest (silenciosa no boot se manual == false)
        bool startCheckAsync(bool manual);

        // Inicia download, validação NRO0 e substituição atômica em thread dedicada
        bool startDownloadAndApplyAsync();

        // Solicita cancelamento imediato da operação em curso
        void requestCancel() noexcept;

        // Recolhe thread finalizada sem bloquear
        void poll();

        bool isBusy() const noexcept { return m_isBusy.load(std::memory_order_relaxed); }
        UpdateProgress getProgress() const;
        const std::string& getTargetNroPath() const noexcept { return m_targetNroPath; }

        // Utilitários puros e testáveis
        static constexpr size_t kMaxChecksumFileBytes = 4096U;

        static std::string resolveExecutablePath(const char* argv0);
        static SemVer parseSemVer(std::string_view versionStr) noexcept;
        static bool isNewerVersion(std::string_view currentVersion, std::string_view remoteVersion) noexcept;
        static ReleaseInfo parseGitHubReleaseJson(std::string_view json);
        static std::string formatReleaseNotes(std::string_view raw, size_t maxChars = 4096);
        static bool parseSha256ChecksumText(
            std::string_view content,
            std::string_view expectedAssetName,
            std::string& outSha256Hex
        );
        static bool computeFileSha256Streaming(
            const std::string& filePath,
            std::string& outSha256Hex,
            const std::atomic<bool>* cancelToken = nullptr
        );
        static bool validateNroFile(const std::string& filePath, uint64_t expectedSize, std::string& outError);
        static bool validateNroFileWithChecksum(
            const std::string& filePath,
            uint64_t expectedSize,
            std::string_view checksumAssetContent,
            std::string_view expectedAssetName,
            std::string& outError,
            const std::atomic<bool>* cancelToken = nullptr
        );
        static bool atomicReplaceFile(const std::string& targetPath, const std::string& tmpPath, std::string& outError);
        // O Horizon não renomeia arquivo aberto, e o romfs mantém o próprio .nro aberto:
        // solta antes da troca e reabre depois, dê certo ou não.
        static bool replaceRunningExecutable(
            const std::string& targetPath,
            const std::string& tmpPath,
            const std::function<void()>& releaseExecutable,
            const std::function<void()>& reopenExecutable,
            std::string& outError
        );
        static void cleanupOrphanArtifacts(const std::string& targetNroPath);
        static std::string formatByteSize(uint64_t bytes);

    private:
        void checkWorker(bool manual);
        void downloadWorker(ReleaseInfo release);
        void setState(
            UpdateState state,
            std::string_view statusDetail,
            std::string_view errorMsg = ""
        );
        void updateTransferProgress(uint64_t downloaded, uint64_t total) noexcept;

        std::string m_targetNroPath;
        std::string m_currentVersion;

        std::thread m_workerThread;
        std::atomic<bool> m_isBusy;
        std::atomic<bool> m_cancelRequested;

        mutable std::mutex m_mutex;
        UpdateProgress m_progress;
    };

} // namespace Network
