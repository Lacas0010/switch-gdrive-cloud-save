#pragma once
#include "../common.hpp"
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace Network {

    inline constexpr uint64_t kResumableUploadThresholdBytes = 5ULL * 1024ULL * 1024ULL; // 5 MB
    inline constexpr size_t kResumableChunkSizeBytes = 2U * 1024U * 1024U;              // 2 MB (múltiplo de 256 KB)
    inline constexpr int kResumableMaxRetriesPerChunk = 3;

    struct ResumableInitRequest {
        std::string url;
        std::string method = "POST";
        std::string metadataJson;
        std::string bearerToken;
        std::string contentType = "application/zip";
        uint64_t totalBytes = 0;
    };

    struct ResumableHttpResponse {
        long httpStatus = 0;
        bool networkError = false;
        bool aborted = false;
        std::string errorText;
        std::string rawHeaders;
        std::string body;
    };

    class IResumableTransport {
    public:
        virtual ~IResumableTransport() = default;

        virtual ResumableHttpResponse initiateSession(
            const ResumableInitRequest& req,
            const std::atomic<bool>* cancelToken
        ) = 0;

        virtual ResumableHttpResponse uploadChunk(
            std::string_view sessionUri,
            const char* data,
            size_t len,
            uint64_t offset,
            uint64_t totalBytes,
            const std::atomic<bool>* cancelToken
        ) = 0;

        virtual ResumableHttpResponse queryStatus(
            std::string_view sessionUri,
            uint64_t totalBytes,
            const std::atomic<bool>* cancelToken
        ) = 0;

        virtual void sleepBackoffMs(int ms) = 0;
    };

    struct ResumableUploadResult {
        bool success = false;
        std::string fileId;
        std::string sessionUri;
        std::string errorMessage;
        uint64_t bytesUploaded = 0;
        int retriesPerformed = 0;
    };

    class ResumableUpload {
    public:
        using ProgressFn = std::function<void(float progress, size_t uploaded, size_t total)>;

        static std::string buildContentRangeHeader(uint64_t start, uint64_t endInclusive, uint64_t totalSize);
        static std::string buildStatusQueryRangeHeader(uint64_t totalSize);
        static std::string extractHeaderCaseInsensitive(std::string_view rawHeaders, std::string_view headerName);
        static bool parseRangeAckOffset(std::string_view rangeHeader, uint64_t& outNextOffset) noexcept;
        static std::string extractJsonStringField(std::string_view json, std::string_view key);

        static ResumableUploadResult execute(
            std::string_view filePath,
            const ResumableInitRequest& initReq,
            IResumableTransport& transport,
            const std::atomic<bool>* cancelToken = nullptr,
            ProgressFn onProgress = nullptr,
            size_t chunkSizeBytes = kResumableChunkSizeBytes
        );
    };

} // namespace Network
