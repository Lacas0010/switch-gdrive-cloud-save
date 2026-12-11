#include "drive_client.hpp"
#include "curl_session.hpp"
#include "resumable_upload.hpp"
#include "../storage/sha256.hpp"
#include "../utils/log.hpp"
#include "../utils/time_util.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>
#include <thread>

#if defined(_WIN32)
#include <direct.h>
#define MKDIR_N(p) _mkdir(p)
#else
#define MKDIR_N(p) mkdir(p, 0777)
#endif

namespace Network {

    namespace {
        struct CurlProgressData {
            const std::atomic<bool>* cancelToken;
            DriveClient::ProgressCallback userCallback;
        };

        static int xferInfoCallback(
            void* clientp,
            curl_off_t dltotal,
            curl_off_t dlnow,
            curl_off_t ultotal,
            curl_off_t ulnow
        ) {
            auto* data = static_cast<CurlProgressData*>(clientp);
            if (data && data->cancelToken && data->cancelToken->load(std::memory_order_relaxed)) {
                return 1; // Cancela transferência curl imediatamente
            }

            if (data && data->userCallback) {
                if (dltotal > 0) {
                    float p = static_cast<float>(dlnow) / static_cast<float>(dltotal);
                    data->userCallback(p, static_cast<size_t>(dlnow), static_cast<size_t>(dltotal));
                } else if (ultotal > 0) {
                    float p = static_cast<float>(ulnow) / static_cast<float>(ultotal);
                    data->userCallback(p, static_cast<size_t>(ulnow), static_cast<size_t>(ultotal));
                }
            }
            return 0;
        }

        static size_t stringWriteCallback(void* contents, size_t size, size_t nmemb, void* userp) {
            size_t total = size * nmemb;
            auto* s = static_cast<std::string*>(userp);
            if (s) {
                s->append(static_cast<char*>(contents), total);
            }
            return total;
        }

        static size_t fileWriteCallback(void* contents, size_t size, size_t nmemb, void* userp) {
            size_t total = size * nmemb;
            auto* fp = static_cast<FILE*>(userp);
            if (fp) {
                return std::fwrite(contents, 1, total, fp);
            }
            return 0;
        }
        static size_t headerWriteCallback(char* buffer, size_t size, size_t nitems, void* userdata) {
            size_t total = size * nitems;
            auto* hdrs = static_cast<std::string*>(userdata);
            if (hdrs && buffer && total > 0) {
                hdrs->append(buffer, total);
            }
            return total;
        }

        struct MultipartStreamReader {
            std::string prefix;
            FILE* file = nullptr;
            uint64_t fileRemaining = 0;
            std::string suffix;
            size_t prefixOffset = 0;
            size_t suffixOffset = 0;
            const std::atomic<bool>* cancelToken = nullptr;
            bool readError = false;

            static size_t readCallback(char* dest, size_t size, size_t nmemb, void* userp) {
                auto* self = static_cast<MultipartStreamReader*>(userp);
                if (!self) return 0;
                if (self->cancelToken && self->cancelToken->load(std::memory_order_relaxed)) {
                    return CURL_READFUNC_ABORT;
                }
                const size_t cap = size * nmemb;
                if (cap == 0) return 0;

                size_t copied = 0;
                if (self->prefixOffset < self->prefix.size()) {
                    const size_t avail = self->prefix.size() - self->prefixOffset;
                    const size_t take = std::min(cap, avail);
                    std::memcpy(dest, self->prefix.data() + self->prefixOffset, take);
                    self->prefixOffset += take;
                    copied += take;
                }

                if (copied < cap && self->fileRemaining > 0 && self->file) {
                    const size_t want = static_cast<size_t>(
                        std::min<uint64_t>(static_cast<uint64_t>(cap - copied), self->fileRemaining)
                    );
                    const size_t n = std::fread(dest + copied, 1, want, self->file);
                    if (n == 0) {
                        self->readError = true;
                        return CURL_READFUNC_ABORT;
                    }
                    self->fileRemaining -= static_cast<uint64_t>(n);
                    copied += n;
                }

                if (copied < cap && self->suffixOffset < self->suffix.size()) {
                    const size_t avail = self->suffix.size() - self->suffixOffset;
                    const size_t take = std::min(cap - copied, avail);
                    std::memcpy(dest + copied, self->suffix.data() + self->suffixOffset, take);
                    self->suffixOffset += take;
                    copied += take;
                }

                return copied;
            }
        };

        static bool findNextJsonObjectSpan(
            std::string_view json,
            size_t searchStart,
            size_t limitEnd,
            size_t& outObjStart,
            size_t& outObjEnd
        ) noexcept {
            size_t start = json.find('{', searchStart);
            if (start == std::string_view::npos || start >= limitEnd) {
                return false;
            }
            int depth = 0;
            bool inString = false;
            bool escaped = false;
            for (size_t i = start; i < limitEnd && i < json.size(); ++i) {
                char c = json[i];
                if (inString) {
                    if (escaped) {
                        escaped = false;
                    } else if (c == '\\') {
                        escaped = true;
                    } else if (c == '"') {
                        inString = false;
                    }
                    continue;
                }
                if (c == '"') {
                    inString = true;
                } else if (c == '{') {
                    ++depth;
                } else if (c == '}') {
                    --depth;
                    if (depth == 0) {
                        outObjStart = start;
                        outObjEnd = i;
                        return true;
                    }
                }
            }
            return false;
        }

        static std::string_view extractNestedJsonObject(std::string_view obj, std::string_view key) noexcept {
            std::string pattern = "\"" + std::string(key) + "\"";
            size_t pos = obj.find(pattern);
            if (pos == std::string_view::npos) return {};
            size_t colon = obj.find(':', pos + pattern.size());
            if (colon == std::string_view::npos) return {};
            size_t first = obj.find_first_not_of(" \t\r\n", colon + 1);
            if (first == std::string_view::npos || obj[first] != '{') return {};
            size_t s = 0, e = 0;
            if (!findNextJsonObjectSpan(obj, first, obj.size(), s, e)) return {};
            return obj.substr(s, e - s + 1);
        }

        static bool parseHex32(std::string_view hexStr, u32& outVal) noexcept {
            if (hexStr.empty() || hexStr.size() > 8) return false;
            u32 val = 0;
            for (char c : hexStr) {
                val <<= 4;
                if (c >= '0' && c <= '9') val |= static_cast<u32>(c - '0');
                else if (c >= 'a' && c <= 'f') val |= static_cast<u32>(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') val |= static_cast<u32>(c - 'A' + 10);
                else return false;
            }
            outVal = val;
            return true;
        }

        static std::string buildAppPropertiesJson(
            u32 crc32,
            uint64_t uncompressedSize,
            std::string_view sha256Hex = ""
        ) {
            char crcBuf[16];
            std::snprintf(crcBuf, sizeof(crcBuf), "%08X", static_cast<unsigned int>(crc32));
            std::string json = "\"appProperties\": {\"crc32\": \"" + std::string(crcBuf) +
                               "\", \"uncompressed_size\": \"" + std::to_string(uncompressedSize) + "\"";
            if (Storage::Sha256::isValidSha256Hex(sha256Hex)) {
                json += ", \"sha256\": \"" + Storage::Sha256::normalizeHexLower(sha256Hex) + "\"";
            }
            json += ", \"source_device\": \"NintendoSwitch\"}";
            return json;
        }

        class CurlResumableTransport final : public IResumableTransport {
        public:
            using HandleProvider = std::function<CURL*(std::unique_lock<std::mutex>&)>;

            explicit CurlResumableTransport(HandleProvider acquireFn)
                : m_acquireFn(std::move(acquireFn)) {}

            ResumableHttpResponse initiateSession(
                const ResumableInitRequest& req,
                const std::atomic<bool>* cancelToken
            ) override {
                std::unique_lock<std::mutex> lock;
                CURL* curl = m_acquireFn(lock);
                ResumableHttpResponse resp;
                if (!curl) {
                    resp.networkError = true;
                    resp.errorText = "Falha ao adquirir handle libcurl.";
                    return resp;
                }

                Core::UniqueCurlSlist headers;
                if (!req.bearerToken.empty()) {
                    std::string auth = "Authorization: Bearer " + req.bearerToken;
                    headers.reset(curl_slist_append(headers.release(), auth.c_str()));
                }
                headers.reset(curl_slist_append(headers.release(), "Content-Type: application/json; charset=UTF-8"));
                std::string xType = "X-Upload-Content-Type: " + req.contentType;
                headers.reset(curl_slist_append(headers.release(), xType.c_str()));
                std::string xLen = "X-Upload-Content-Length: " + std::to_string(req.totalBytes);
                headers.reset(curl_slist_append(headers.release(), xLen.c_str()));

                curl_easy_setopt(curl, CURLOPT_URL, req.url.c_str());
                if (req.method == "PATCH") {
                    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PATCH");
                } else {
                    curl_easy_setopt(curl, CURLOPT_POST, 1L);
                }
                curl_easy_setopt(curl, CURLOPT_POSTFIELDS, req.metadataJson.data());
                curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(req.metadataJson.size()));
                curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers.get());

                return perform(curl, cancelToken);
            }

            ResumableHttpResponse uploadChunk(
                std::string_view sessionUri,
                const char* data,
                size_t len,
                uint64_t offset,
                uint64_t totalBytes,
                const std::atomic<bool>* cancelToken
            ) override {
                std::unique_lock<std::mutex> lock;
                CURL* curl = m_acquireFn(lock);
                ResumableHttpResponse resp;
                if (!curl) {
                    resp.networkError = true;
                    resp.errorText = "Falha ao adquirir handle libcurl.";
                    return resp;
                }

                std::string urlStr(sessionUri);
                std::string contentRange = ResumableUpload::buildContentRangeHeader(offset, offset + len - 1ULL, totalBytes);
                Core::UniqueCurlSlist headers;
                headers.reset(curl_slist_append(headers.release(), contentRange.c_str()));

                curl_easy_setopt(curl, CURLOPT_URL, urlStr.c_str());
                curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PUT");
                curl_easy_setopt(curl, CURLOPT_POSTFIELDS, data);
                curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(len));
                curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers.get());

                return perform(curl, cancelToken);
            }

            ResumableHttpResponse queryStatus(
                std::string_view sessionUri,
                uint64_t totalBytes,
                const std::atomic<bool>* cancelToken
            ) override {
                std::unique_lock<std::mutex> lock;
                CURL* curl = m_acquireFn(lock);
                ResumableHttpResponse resp;
                if (!curl) {
                    resp.networkError = true;
                    resp.errorText = "Falha ao adquirir handle libcurl.";
                    return resp;
                }

                std::string urlStr(sessionUri);
                std::string contentRange = ResumableUpload::buildStatusQueryRangeHeader(totalBytes);
                Core::UniqueCurlSlist headers;
                headers.reset(curl_slist_append(headers.release(), "Content-Length: 0"));
                headers.reset(curl_slist_append(headers.release(), contentRange.c_str()));

                curl_easy_setopt(curl, CURLOPT_URL, urlStr.c_str());
                curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PUT");
                curl_easy_setopt(curl, CURLOPT_POSTFIELDS, "");
                curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, 0L);
                curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers.get());

                return perform(curl, cancelToken);
            }

            void sleepBackoffMs(int ms) override {
                if (ms > 0) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
                }
            }

        private:
            static ResumableHttpResponse perform(CURL* curl, const std::atomic<bool>* cancelToken) {
                ResumableHttpResponse resp;
                CurlProgressData progData{cancelToken, nullptr};

                curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, stringWriteCallback);
                curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp.body);
                curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, headerWriteCallback);
                curl_easy_setopt(curl, CURLOPT_HEADERDATA, &resp.rawHeaders);
                curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, xferInfoCallback);
                curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &progData);
                curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);

                CURLcode rc = curl_easy_perform(curl);
                curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &resp.httpStatus);
                if (rc == CURLE_ABORTED_BY_CALLBACK) {
                    resp.aborted = true;
                    resp.errorText = "Upload cancelado";
                } else if (rc != CURLE_OK) {
                    resp.networkError = true;
                    resp.errorText = curl_easy_strerror(rc);
                }
                return resp;
            }

            HandleProvider m_acquireFn;
        };
    }

    DriveClient::DriveClient()
        : m_folderName("Switch Saves"),
          m_configFilePath("sdmc:/config/gdrive-sync/config.json") {
        curl_global_init(CURL_GLOBAL_DEFAULT);
        m_easyHandle.reset(curl_easy_init());
        loadConfig();
        applyEnvironmentOverrides();
    }

    DriveClient::~DriveClient() {
        saveConfig();
        {
            std::lock_guard<std::mutex> curlLock(m_curlMutex);
            m_easyHandle.reset();
        }
        curl_global_cleanup();
    }

    CURL* DriveClient::acquireReusableEasyHandle() {
        if (!m_easyHandle) {
            m_easyHandle.reset(curl_easy_init());
        } else {
            curl_easy_reset(m_easyHandle.get());
        }
        if (m_easyHandle) {
            applyReusableCurlDefaults(m_easyHandle.get());
        }
        return m_easyHandle.get();
    }

    void DriveClient::invalidateSessionCaches() noexcept {
        m_tokenExpiresAt.store(0, std::memory_order_relaxed);
        std::lock_guard<std::mutex> lock(m_mutex);
        m_rootFolderVerified = false;
        m_folderCache.clear();
    }

    std::string DriveClient::urlEncode(std::string_view value) {
        static constexpr char kHex[] = "0123456789ABCDEF";
        std::string result;
        result.reserve(value.size() + value.size() / 4U);
        for (unsigned char c : value) {
            if ((c >= 'A' && c <= 'Z') ||
                (c >= 'a' && c <= 'z') ||
                (c >= '0' && c <= '9') ||
                c == '-' || c == '_' || c == '.' || c == '~') {
                result.push_back(static_cast<char>(c));
            } else {
                result.push_back('%');
                result.push_back(kHex[(c >> 4U) & 0x0FU]);
                result.push_back(kHex[c & 0x0FU]);
            }
        }
        return result;
    }

    std::string DriveClient::extractJsonString(std::string_view json, std::string_view key) {
        std::string pattern = "\"" + std::string(key) + "\"";
        size_t pos = json.find(pattern);
        if (pos == std::string_view::npos) return "";

        size_t colon = json.find(':', pos + pattern.size());
        if (colon == std::string_view::npos) return "";

        size_t start = json.find_first_not_of(" \t\r\n", colon + 1);
        if (start == std::string_view::npos) return "";

        if (json[start] == '"') {
            size_t end = json.find('"', start + 1);
            if (end == std::string_view::npos) return "";
            return std::string(json.substr(start + 1, end - start - 1));
        } else {
            size_t end = json.find_first_of(",}\r\n", start);
            if (end == std::string_view::npos) end = json.size();
            return std::string(json.substr(start, end - start));
        }
    }

    std::string DriveClient::extractNextPageToken(std::string_view json) {
        size_t pos = json.find("\"nextPageToken\"");
        if (pos == std::string_view::npos) return "";
        size_t colon = json.find(':', pos + 15U);
        if (colon == std::string_view::npos) return "";
        size_t start = json.find_first_not_of(" \t\r\n", colon + 1U);
        if (start == std::string_view::npos || json[start] != '"') return "";
        size_t end = json.find('"', start + 1U);
        if (end == std::string_view::npos) return "";
        return std::string(json.substr(start + 1U, end - start - 1U));
    }

    bool DriveClient::loadConfig() {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto fp = Core::openFile(m_configFilePath.c_str(), "r");
        if (!fp) return false;

        std::fseek(fp.get(), 0, SEEK_END);
        long sz = std::ftell(fp.get());
        std::fseek(fp.get(), 0, SEEK_SET);

        if (sz <= 0) return false;
        std::string content(static_cast<size_t>(sz), '\0');
        if (std::fread(&content[0], 1, static_cast<size_t>(sz), fp.get()) != static_cast<size_t>(sz)) {
            return false;
        }

        std::string fn = extractJsonString(content, "folder_name");
        if (!fn.empty()) m_folderName = fn;
        m_folderId = extractJsonString(content, "folder_id");
        m_clientId = extractJsonString(content, "client_id");
        m_clientSecret = extractJsonString(content, "client_secret");
        m_accessToken = extractJsonString(content, "access_token");
        m_refreshToken = extractJsonString(content, "refresh_token");

        std::string maxSnapStr = extractJsonString(content, "max_snapshots");
        if (!maxSnapStr.empty()) {
            char* endPtr = nullptr;
            long parsed = std::strtol(maxSnapStr.c_str(), &endPtr, 10);
            if (endPtr != maxSnapStr.c_str()) {
                m_maxSnapshots = (parsed < 0) ? 0 : static_cast<int>(parsed);
            }
        }

        std::string dropPctStr = extractJsonString(content, "max_size_drop_percent");
        if (!dropPctStr.empty()) {
            char* endPtr = nullptr;
            double parsedPct = std::strtod(dropPctStr.c_str(), &endPtr);
            if (endPtr != dropPctStr.c_str()) {
                if (parsedPct < 0.0) parsedPct = 0.0;
                if (parsedPct > 100.0) parsedPct = 100.0;
                m_maxSizeDropRatio = parsedPct / 100.0;
            }
        }

        std::string forceStr = extractJsonString(content, "force_upload");
        if (forceStr == "true" || forceStr == "1") {
            m_forceUpload = true;
        }

        std::string maxWeeklyStr = extractJsonString(content, "max_weekly_snapshots");
        if (!maxWeeklyStr.empty()) {
            char* endPtr = nullptr;
            long parsed = std::strtol(maxWeeklyStr.c_str(), &endPtr, 10);
            if (endPtr != maxWeeklyStr.c_str()) {
                m_maxWeeklySnapshots = (parsed < 0) ? 0 : static_cast<int>(parsed);
            }
        }

        std::string dryStr = extractJsonString(content, "dry_run");
        if (dryStr == "true" || dryStr == "1") {
            m_dryRun = true;
        }

        m_tokenExpiresAt.store(0, std::memory_order_relaxed);
        m_rootFolderVerified = false;
        m_folderCache.clear();
        return true;
    }

    void DriveClient::applyEnvironmentOverrides() {
        const char* dropEnv = std::getenv("GDRIVE_SYNC_MAX_SIZE_DROP_PERCENT");
        if (dropEnv && dropEnv[0] != '\0') {
            char* endPtr = nullptr;
            double parsedPct = std::strtod(dropEnv, &endPtr);
            if (endPtr != dropEnv) {
                setMaxSizeDropRatio(parsedPct / 100.0);
            }
        }

        const char* forceEnv = std::getenv("GDRIVE_SYNC_FORCE");
        if (forceEnv && (std::strcmp(forceEnv, "1") == 0 || std::strcmp(forceEnv, "true") == 0)) {
            m_forceUpload = true;
        }

        const char* weeklyEnv = std::getenv("GDRIVE_SYNC_MAX_WEEKLY_SNAPSHOTS");
        if (weeklyEnv && weeklyEnv[0] != '\0') {
            char* endPtr = nullptr;
            long parsed = std::strtol(weeklyEnv, &endPtr, 10);
            if (endPtr != weeklyEnv) {
                setMaxWeeklySnapshots(static_cast<int>(parsed));
            }
        }

        const char* dryEnv = std::getenv("GDRIVE_SYNC_DRY_RUN");
        if (dryEnv && (std::strcmp(dryEnv, "1") == 0 || std::strcmp(dryEnv, "true") == 0)) {
            m_dryRun = true;
        }
    }

    bool DriveClient::saveConfig() {
        std::lock_guard<std::mutex> lock(m_mutex);
        MKDIR_N("sdmc:/config");
        MKDIR_N("sdmc:/config/gdrive-sync");

        auto fp = Core::openFile(m_configFilePath.c_str(), "w");
        if (!fp) return false;

        int dropPct = static_cast<int>(m_maxSizeDropRatio * 100.0 + 0.5);
        std::fprintf(fp.get(), "{\n");
        std::fprintf(fp.get(), "  \"folder_name\": \"%s\",\n", m_folderName.c_str());
        std::fprintf(fp.get(), "  \"folder_id\": \"%s\",\n", m_folderId.c_str());
        std::fprintf(fp.get(), "  \"client_id\": \"%s\",\n", m_clientId.c_str());
        std::fprintf(fp.get(), "  \"client_secret\": \"%s\",\n", m_clientSecret.c_str());
        std::fprintf(fp.get(), "  \"access_token\": \"%s\",\n", m_accessToken.c_str());
        std::fprintf(fp.get(), "  \"refresh_token\": \"%s\",\n", m_refreshToken.c_str());
        std::fprintf(fp.get(), "  \"max_snapshots\": %d,\n", m_maxSnapshots);
        std::fprintf(fp.get(), "  \"max_weekly_snapshots\": %d,\n", m_maxWeeklySnapshots);
        std::fprintf(fp.get(), "  \"max_size_drop_percent\": %d\n", dropPct);
        std::fprintf(fp.get(), "}\n");
        m_tokenExpiresAt.store(0, std::memory_order_relaxed);
        m_rootFolderVerified = false;
        m_folderCache.clear();
        return true;
    }

    bool DriveClient::isConfigured() const noexcept {
        return !m_clientId.empty() && !m_refreshToken.empty();
    }

    CURLcode DriveClient::executeCurlRequest(
        CURL* curl,
        std::string* outResponse,
        const std::atomic<bool>* cancelToken
    ) {
        CurlProgressData progData{cancelToken, nullptr};

        applyReusableCurlDefaults(curl);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, xferInfoCallback);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &progData);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);

        if (outResponse) {
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, stringWriteCallback);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, outResponse);
        }

        CURLcode rc = curl_easy_perform(curl);
        if (rc == CURLE_OK) {
            long httpCode = 0;
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
            if (httpCode == 401L) {
                m_tokenExpiresAt.store(0, std::memory_order_relaxed);
            }
        }
        return rc;
    }

    std::string DriveClient::httpGet(
        std::string_view url,
        std::string_view bearerToken,
        const std::atomic<bool>* cancelToken
    ) {
        std::lock_guard<std::mutex> curlLock(m_curlMutex);
        CURL* curl = acquireReusableEasyHandle();
        if (!curl) return "";

        std::string urlStr(url);
        std::string resp;
        curl_easy_setopt(curl, CURLOPT_URL, urlStr.c_str());

        Core::UniqueCurlSlist headers;
        if (!bearerToken.empty()) {
            std::string authHdr = "Authorization: Bearer " + std::string(bearerToken);
            headers.reset(curl_slist_append(headers.release(), authHdr.c_str()));
            curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers.get());
        }

        CURLcode res = executeCurlRequest(curl, &resp, cancelToken);
        return (res == CURLE_OK) ? resp : "";
    }

    std::string DriveClient::httpPost(
        std::string_view url,
        std::string_view postData,
        std::string_view bearerToken,
        const std::atomic<bool>* cancelToken
    ) {
        std::lock_guard<std::mutex> curlLock(m_curlMutex);
        CURL* curl = acquireReusableEasyHandle();
        if (!curl) return "";

        std::string urlStr(url);
        std::string postStr(postData);
        std::string resp;

        curl_easy_setopt(curl, CURLOPT_URL, urlStr.c_str());
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, postStr.c_str());

        Core::UniqueCurlSlist headers;
        if (!postStr.empty() && postStr.front() == '{') {
            headers.reset(curl_slist_append(headers.release(), "Content-Type: application/json; charset=UTF-8"));
        } else {
            headers.reset(curl_slist_append(headers.release(), "Content-Type: application/x-www-form-urlencoded"));
        }
        if (!bearerToken.empty()) {
            std::string authHdr = "Authorization: Bearer " + std::string(bearerToken);
            headers.reset(curl_slist_append(headers.release(), authHdr.c_str()));
        }
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers.get());

        CURLcode res = executeCurlRequest(curl, &resp, cancelToken);
        return (res == CURLE_OK) ? resp : "";
    }

    std::string DriveClient::httpPatch(
        std::string_view url,
        std::string_view patchJson,
        std::string_view bearerToken,
        const std::atomic<bool>* cancelToken
    ) {
        std::lock_guard<std::mutex> curlLock(m_curlMutex);
        CURL* curl = acquireReusableEasyHandle();
        if (!curl) return "";

        std::string urlStr(url);
        std::string jsonStr(patchJson);
        std::string resp;

        curl_easy_setopt(curl, CURLOPT_URL, urlStr.c_str());
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PATCH");
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, jsonStr.c_str());

        Core::UniqueCurlSlist headers;
        headers.reset(curl_slist_append(headers.release(), "Content-Type: application/json; charset=UTF-8"));
        if (!bearerToken.empty()) {
            std::string authHdr = "Authorization: Bearer " + std::string(bearerToken);
            headers.reset(curl_slist_append(headers.release(), authHdr.c_str()));
        }
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers.get());

        CURLcode res = executeCurlRequest(curl, &resp, cancelToken);
        return (res == CURLE_OK) ? resp : "";
    }

    bool DriveClient::httpDelete(
        std::string_view url,
        std::string_view bearerToken,
        const std::atomic<bool>* cancelToken
    ) {
        std::lock_guard<std::mutex> curlLock(m_curlMutex);
        CURL* curl = acquireReusableEasyHandle();
        if (!curl) return false;

        std::string urlStr(url);
        std::string resp;
        curl_easy_setopt(curl, CURLOPT_URL, urlStr.c_str());
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "DELETE");

        Core::UniqueCurlSlist headers;
        if (!bearerToken.empty()) {
            std::string authHdr = "Authorization: Bearer " + std::string(bearerToken);
            headers.reset(curl_slist_append(headers.release(), authHdr.c_str()));
            curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers.get());
        }

        CURLcode res = executeCurlRequest(curl, &resp, cancelToken);
        if (res != CURLE_OK) return false;
        long httpCode = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
        return (httpCode == 0 || (httpCode >= 200 && httpCode < 300) || httpCode == 404);
    }

    bool DriveClient::deleteFile(std::string_view fileId, const std::atomic<bool>* cancelToken) {
        if (fileId.empty()) return false;
        if (!refreshAccessToken(nullptr, cancelToken)) return false;
        std::string url = "https://www.googleapis.com/drive/v3/files/" + std::string(fileId);
        return httpDelete(url, m_accessToken, cancelToken);
    }

    bool DriveClient::trashFile(std::string_view fileId, const std::atomic<bool>* cancelToken) {
        if (fileId.empty()) return false;
        if (!refreshAccessToken(nullptr, cancelToken)) return false;
        std::string url = "https://www.googleapis.com/drive/v3/files/" + std::string(fileId) + "?fields=id";
        std::string resp = httpPatch(url, "{\"trashed\": true}", m_accessToken, cancelToken);
        return !resp.empty() && resp.find("\"error\"") == std::string::npos;
    }

    bool DriveClient::refreshAccessToken(
        std::string* outError,
        const std::atomic<bool>* cancelToken,
        bool forceRefresh
    ) {
        if (!forceRefresh && !m_accessToken.empty()) {
            const std::time_t exp = m_tokenExpiresAt.load(std::memory_order_relaxed);
            if (exp > 0) {
                const std::time_t now = std::time(nullptr);
                if (now + 120 < exp) {
                    return true;
                }
            }
        }

        if (m_refreshToken.empty()) {
            if (outError) *outError = "Refresh token ausente no config.json";
            return false;
        }

        std::string postData = "client_id=" + urlEncode(m_clientId) +
                               "&client_secret=" + urlEncode(m_clientSecret) +
                               "&refresh_token=" + urlEncode(m_refreshToken) +
                               "&grant_type=refresh_token";

        std::string resp = httpPost("https://oauth2.googleapis.com/token", postData, "", cancelToken);
        if (resp.empty()) {
            if (outError) *outError = "Sem resposta do servidor de autenticação do Google";
            return false;
        }

        std::string newTok = extractJsonString(resp, "access_token");
        if (!newTok.empty()) {
            long expiresIn = 3600L;
            std::string expStr = extractJsonString(resp, "expires_in");
            if (!expStr.empty()) {
                char* endPtr = nullptr;
                long parsed = std::strtol(expStr.c_str(), &endPtr, 10);
                if (endPtr != expStr.c_str() && parsed >= 60L && parsed <= 86400L) {
                    expiresIn = parsed;
                }
            }
            m_tokenExpiresAt.store(std::time(nullptr) + static_cast<std::time_t>(expiresIn), std::memory_order_relaxed);
            if (m_accessToken != newTok) {
                m_accessToken = newTok;
                saveConfig();
            }
            return true;
        }

        m_tokenExpiresAt.store(0, std::memory_order_relaxed);
        std::string errDesc = extractJsonString(resp, "error_description");
        if (errDesc.empty()) errDesc = extractJsonString(resp, "error");
        if (outError) *outError = errDesc.empty() ? "Erro ao renovar token" : errDesc;
        return false;
    }

    bool DriveClient::testConnection(std::string* outError) {
        if (!refreshAccessToken(outError, nullptr, true)) {
            return false;
        }
        std::string resp = httpGet("https://www.googleapis.com/drive/v3/about?fields=user", m_accessToken);
        if (resp.find("\"user\"") != std::string::npos || resp.find("\"displayName\"") != std::string::npos) {
            return true;
        }
        if (outError) *outError = "Falha ao validar permissões no Google Drive API";
        return false;
    }

    std::string DriveClient::ensureFolderExists(std::string_view folderName, const std::atomic<bool>* cancelToken) {
        if (!refreshAccessToken(nullptr, cancelToken)) {
            return "";
        }

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_rootFolderVerified && !m_folderId.empty() && folderName == m_folderName) {
                return m_folderId;
            }
        }

        // 1. Reutiliza m_folderId salvo no config.json se ainda existir no Drive
        if (!m_folderId.empty()) {
            std::string checkUrl = "https://www.googleapis.com/drive/v3/files/" + m_folderId + "?fields=id,trashed";
            std::string checkResp = httpGet(checkUrl, m_accessToken, cancelToken);
            if (!checkResp.empty() && checkResp.find("\"error\"") == std::string::npos) {
                std::string verifiedId = extractJsonString(checkResp, "id");
                if (!verifiedId.empty()) {
                    if (checkResp.find("\"trashed\": true") != std::string::npos ||
                        checkResp.find("\"trashed\":true") != std::string::npos) {
                        httpPatch("https://www.googleapis.com/drive/v3/files/" + verifiedId + "?fields=id", "{\"trashed\": false}", m_accessToken, cancelToken);
                    }
                    if (folderName == m_folderName) {
                        std::lock_guard<std::mutex> lock(m_mutex);
                        m_rootFolderVerified = true;
                    }
                    return verifiedId;
                }
            }
        }

        // 2. Busca pasta raiz mais antiga (orderBy=createdTime) para evitar duplicatas
        std::string q = "mimeType='application/vnd.google-apps.folder' and name='" + std::string(folderName) + "' and 'root' in parents and trashed=false";
        std::string url = "https://www.googleapis.com/drive/v3/files?q=" + urlEncode(q) + "&fields=files(id)&orderBy=createdTime";
        std::string resp = httpGet(url, m_accessToken, cancelToken);

        // Guarda anti-duplicação: nunca cria pasta nova se a consulta GET falhou
        if (resp.empty() || resp.find("\"error\"") != std::string::npos || resp.find("\"files\"") == std::string::npos) {
            Utils::Logger::log("DRIVE", "Falha ao consultar pasta raiz no Drive; abortando criação para evitar duplicatas.");
            return "";
        }

        std::string foundId = extractJsonString(resp, "id");
        if (!foundId.empty()) {
            m_folderId = foundId;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_rootFolderVerified = (folderName == m_folderName);
            }
            saveConfig();
            return foundId;
        }

        // 3. Verifica também na lixeira antes de criar uma nova pasta
        std::string trashQ = "mimeType='application/vnd.google-apps.folder' and name='" + std::string(folderName) + "' and 'root' in parents and trashed=true";
        std::string trashUrl = "https://www.googleapis.com/drive/v3/files?q=" + urlEncode(trashQ) + "&fields=files(id)&orderBy=createdTime";
        std::string trashResp = httpGet(trashUrl, m_accessToken, cancelToken);
        std::string trashedId = extractJsonString(trashResp, "id");
        if (!trashedId.empty()) {
            httpPatch("https://www.googleapis.com/drive/v3/files/" + trashedId + "?fields=id", "{\"trashed\": false}", m_accessToken, cancelToken);
            m_folderId = trashedId;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_rootFolderVerified = (folderName == m_folderName);
            }
            saveConfig();
            Utils::Logger::log("DRIVE", "Pasta raiz recuperada da lixeira: " + trashedId);
            return trashedId;
        }

        // 4. Somente cria nova pasta se confirmado que não existe nenhuma
        std::string createJson = "{\"name\": \"" + std::string(folderName) + "\", \"mimeType\": \"application/vnd.google-apps.folder\"}";
        std::string createResp = httpPost("https://www.googleapis.com/drive/v3/files?fields=id", createJson, m_accessToken, cancelToken);
        std::string newId = extractJsonString(createResp, "id");
        if (!newId.empty()) {
            m_folderId = newId;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                m_rootFolderVerified = (folderName == m_folderName);
            }
            saveConfig();
            return newId;
        }
        return "";
    }

    std::string DriveClient::ensureSubFolderExists(
        std::string_view folderName,
        std::string_view parentFolderId,
        const std::atomic<bool>* cancelToken
    ) {
        if (parentFolderId.empty()) return "";
        if (!refreshAccessToken(nullptr, cancelToken)) {
            return "";
        }

        std::string cacheKey = std::string(parentFolderId) + "/" + std::string(folderName);
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            auto it = m_folderCache.find(cacheKey);
            if (it != m_folderCache.end() && !it->second.empty()) {
                return it->second;
            }
        }

        std::string q = "mimeType='application/vnd.google-apps.folder' and name='" + std::string(folderName) + "' and '" + std::string(parentFolderId) + "' in parents and trashed=false";
        std::string url = "https://www.googleapis.com/drive/v3/files?q=" + urlEncode(q) + "&fields=files(id)&orderBy=createdTime";
        std::string resp = httpGet(url, m_accessToken, cancelToken);

        if (resp.empty() || resp.find("\"error\"") != std::string::npos || resp.find("\"files\"") == std::string::npos) {
            return "";
        }

        std::string foundId = extractJsonString(resp, "id");
        if (!foundId.empty()) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_folderCache[cacheKey] = foundId;
            return foundId;
        }

        std::string createJson = "{\"name\": \"" + std::string(folderName) + "\", \"mimeType\": \"application/vnd.google-apps.folder\", \"parents\": [\"" + std::string(parentFolderId) + "\"]}";
        std::string createResp = httpPost("https://www.googleapis.com/drive/v3/files?fields=id", createJson, m_accessToken, cancelToken);
        std::string createdId = extractJsonString(createResp, "id");
        if (!createdId.empty()) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_folderCache[cacheKey] = createdId;
        }
        return createdId;
    }

    std::string DriveClient::findFileInFolder(
        std::string_view fileName,
        std::string_view parentFolderId,
        const std::atomic<bool>* cancelToken
    ) {
        refreshAccessToken(nullptr, cancelToken);

        // 1. Procura arquivo ativo
        std::string rawQ = "name='" + std::string(fileName) + "' and '" + std::string(parentFolderId) + "' in parents and trashed=false";
        std::string searchUrl = "https://www.googleapis.com/drive/v3/files?q=" + urlEncode(rawQ) + "&fields=files(id)&orderBy=createdTime";
        std::string resp = httpGet(searchUrl, m_accessToken, cancelToken);

        std::string foundId = extractJsonString(resp, "id");
        if (!foundId.empty()) {
            return foundId;
        }

        // 2. Se não encontrou, busca na lixeira e recupera via PATCH {"trashed": false}
        std::string trashQ = "name='" + std::string(fileName) + "' and '" + std::string(parentFolderId) + "' in parents and trashed=true";
        std::string trashUrl = "https://www.googleapis.com/drive/v3/files?q=" + urlEncode(trashQ) + "&fields=files(id)";
        std::string trashResp = httpGet(trashUrl, m_accessToken, cancelToken);
        foundId = extractJsonString(trashResp, "id");

        if (!foundId.empty()) {
            httpPatch("https://www.googleapis.com/drive/v3/files/" + foundId + "?fields=id", "{\"trashed\": false}", m_accessToken, cancelToken);
            Utils::Logger::log("DRIVE", "Arquivo recuperado da lixeira com sucesso: " + std::string(fileName));
            return foundId;
        }

        return "";
    }

    bool DriveClient::uploadSaveLockstep(
        u64 titleId,
        std::string_view accountUid,
        std::string_view zipFilePath,
        u32 crc32,
        std::time_t timestampUtc,
        const std::atomic<bool>* cancelToken,
        ProgressCallback onProgress,
        std::string* outError,
        uint64_t uncompressedSize,
        std::string* outRootFileId,
        std::string* outSnapshotFileId,
        std::string_view sha256Hex
    ) {
        if (outRootFileId) outRootFileId->clear();
        if (outSnapshotFileId) outSnapshotFileId->clear();

        if (!refreshAccessToken(outError, cancelToken)) {
            return false;
        }

        std::string rootFolderId = ensureFolderExists(m_folderName, cancelToken);
        if (rootFolderId.empty()) {
            if (outError) *outError = "Pasta raiz '" + m_folderName + "' não encontrada no Google Drive";
            return false;
        }

        char tidHex[32];
        std::snprintf(tidHex, sizeof(tidHex), "%016llX", static_cast<unsigned long long>(titleId));

        std::string titleFolderId = ensureSubFolderExists(tidHex, rootFolderId, cancelToken);
        std::string accountFolderId = ensureSubFolderExists(accountUid, titleFolderId, cancelToken);

        std::string zipStr(zipFilePath);
        struct stat zipStat{};
        if (stat(zipStr.c_str(), &zipStat) != 0 || zipStat.st_size <= 0) {
            if (outError) *outError = "Arquivo ZIP local inacessível para upload";
            return false;
        }
        uint64_t fileSize = static_cast<uint64_t>(zipStat.st_size);
        std::string appPropsJson = buildAppPropertiesJson(crc32, uncompressedSize, sha256Hex);

        // 1. Envio do Arquivo Raiz Mutável: Switch Saves/save_<TitleID>.zip
        std::string rootFileName = "save_" + std::string(tidHex) + ".zip";
        std::string existingRootFileId = findFileInFolder(rootFileName, rootFolderId, cancelToken);

        auto sendDriveFile = [&](
            std::string_view fileName,
            std::string_view parentId,
            std::string_view existingFileId,
            ProgressCallback stepProgress,
            std::string* stepErr,
            std::string* outUploadedId
        ) -> bool {
            std::string metaJson = existingFileId.empty()
                ? ("{\"name\": \"" + std::string(fileName) + "\", \"parents\": [\"" + std::string(parentId) + "\"], " + appPropsJson + "}")
                : ("{\"name\": \"" + std::string(fileName) + "\", " + appPropsJson + "}");

            if (fileSize >= kResumableUploadThresholdBytes) {
                CurlResumableTransport transport([this](std::unique_lock<std::mutex>& outLock) -> CURL* {
                    outLock = std::unique_lock<std::mutex>(m_curlMutex);
                    return acquireReusableEasyHandle();
                });

                ResumableInitRequest initReq;
                if (!existingFileId.empty()) {
                    initReq.url = "https://www.googleapis.com/upload/drive/v3/files/" + std::string(existingFileId) + "?uploadType=resumable&fields=id";
                    initReq.method = "PATCH";
                } else {
                    initReq.url = "https://www.googleapis.com/upload/drive/v3/files?uploadType=resumable&fields=id";
                    initReq.method = "POST";
                }
                initReq.metadataJson = metaJson;
                initReq.bearerToken = m_accessToken;
                initReq.contentType = "application/zip";
                initReq.totalBytes = fileSize;

                auto resUp = ResumableUpload::execute(
                    zipStr,
                    initReq,
                    transport,
                    cancelToken,
                    std::move(stepProgress)
                );
                if (!resUp.success) {
                    if (stepErr) *stepErr = resUp.errorMessage;
                    return false;
                }
                if (outUploadedId) {
                    *outUploadedId = !resUp.fileId.empty() ? resUp.fileId : std::string(existingFileId);
                }
                return true;
            }

            auto fp = Core::openFile(zipStr.c_str(), "rb");
            if (!fp) {
                if (stepErr) *stepErr = "Arquivo ZIP local inacessível para upload";
                return false;
            }

            MultipartStreamReader reader;
            reader.prefix =
                "--foo_bar_baz\r\n"
                "Content-Type: application/json; charset=UTF-8\r\n\r\n" +
                metaJson +
                "\r\n\r\n--foo_bar_baz\r\n"
                "Content-Type: application/zip\r\n\r\n";
            reader.file = fp.get();
            reader.fileRemaining = fileSize;
            reader.suffix = "\r\n--foo_bar_baz--";
            reader.cancelToken = cancelToken;

            const uint64_t totalPayloadSize =
                static_cast<uint64_t>(reader.prefix.size()) +
                fileSize +
                static_cast<uint64_t>(reader.suffix.size());

            std::lock_guard<std::mutex> curlLock(m_curlMutex);
            CURL* curl = acquireReusableEasyHandle();
            if (!curl) return false;

            std::string response;
            Core::UniqueCurlSlist headers;
            std::string authHdr = "Authorization: Bearer " + m_accessToken;
            headers.reset(curl_slist_append(headers.release(), authHdr.c_str()));
            headers.reset(curl_slist_append(headers.release(), "Content-Type: multipart/related; boundary=\"foo_bar_baz\""));
            headers.reset(curl_slist_append(headers.release(), "Expect:"));

            if (!existingFileId.empty()) {
                std::string patchUrl = "https://www.googleapis.com/upload/drive/v3/files/" + std::string(existingFileId) + "?uploadType=multipart&fields=id";
                curl_easy_setopt(curl, CURLOPT_URL, patchUrl.c_str());
                curl_easy_setopt(curl, CURLOPT_POST, 1L);
                curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PATCH");
            } else {
                std::string postUrl = "https://www.googleapis.com/upload/drive/v3/files?uploadType=multipart&fields=id";
                curl_easy_setopt(curl, CURLOPT_URL, postUrl.c_str());
                curl_easy_setopt(curl, CURLOPT_POST, 1L);
            }

            curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers.get());
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, nullptr);
            curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(totalPayloadSize));
            curl_easy_setopt(curl, CURLOPT_READFUNCTION, MultipartStreamReader::readCallback);
            curl_easy_setopt(curl, CURLOPT_READDATA, &reader);

            CurlProgressData progData{cancelToken, stepProgress};
            curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, xferInfoCallback);
            curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &progData);
            curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);

            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, stringWriteCallback);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);

            CURLcode res = curl_easy_perform(curl);
            long httpCode = 0;
            if (res == CURLE_OK) {
                curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &httpCode);
                if (httpCode == 401L) {
                    m_tokenExpiresAt.store(0, std::memory_order_relaxed);
                }
            }
            if (res != CURLE_OK || reader.readError) {
                if (stepErr) {
                    if (reader.readError) {
                        *stepErr = "Falha na leitura em streaming do arquivo ZIP local";
                    } else if (res == CURLE_ABORTED_BY_CALLBACK) {
                        *stepErr = "Upload cancelado";
                    } else {
                        *stepErr = curl_easy_strerror(res);
                    }
                }
                return false;
            }
            if (outUploadedId) {
                std::string parsedId = extractJsonString(response, "id");
                *outUploadedId = !parsedId.empty() ? parsedId : std::string(existingFileId);
            }
            return true;
        };

        std::string uploadedRootId;
        if (!sendDriveFile(rootFileName, rootFolderId, existingRootFileId, std::move(onProgress), outError, &uploadedRootId)) {
            return false;
        }
        if (outRootFileId) *outRootFileId = uploadedRootId;

        // 2. Envio do Snapshot Append-Only Versionado:
        // Switch Saves/<TitleID>/<AccountUid>/<TitleID>_<AccountUid>_<TimestampUTC>_<CRC32>.zip
        char snapFileName[256];
        std::snprintf(snapFileName, sizeof(snapFileName), "%s_%.*s_%lld_%08X.zip",
                      tidHex, static_cast<int>(accountUid.size()), accountUid.data(),
                      static_cast<long long>(timestampUtc), crc32);

        std::string uploadedSnapId;
        sendDriveFile(snapFileName, accountFolderId, "", nullptr, nullptr, &uploadedSnapId);
        if (outSnapshotFileId) *outSnapshotFileId = uploadedSnapId;
        m_tokenExpiresAt.store(0, std::memory_order_relaxed);
        m_rootFolderVerified = false;
        m_folderCache.clear();
        return true;
    }

    bool DriveClient::downloadFile(
        std::string_view fileId,
        std::string_view destinationPath,
        const std::atomic<bool>* cancelToken,
        ProgressCallback onProgress,
        std::string* outError
    ) {
        if (!refreshAccessToken(outError, cancelToken)) {
            return false;
        }

        std::string destStr(destinationPath);
        auto fp = Core::openFile(destStr.c_str(), "wb");
        if (!fp) {
            if (outError) *outError = "Falha ao criar arquivo de destino local";
            return false;
        }

        std::lock_guard<std::mutex> curlLock(m_curlMutex);
        CURL* curl = acquireReusableEasyHandle();
        if (!curl) return false;

        std::string url = "https://www.googleapis.com/drive/v3/files/" + std::string(fileId) + "?alt=media";
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());

        Core::UniqueCurlSlist headers;
        std::string authHdr = "Authorization: Bearer " + m_accessToken;
        headers.reset(curl_slist_append(headers.release(), authHdr.c_str()));
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers.get());

        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, fileWriteCallback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, fp.get());

        CurlProgressData progData{cancelToken, onProgress};
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, xferInfoCallback);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &progData);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);

        CURLcode res = executeCurlRequest(curl, nullptr, cancelToken);
        fp.reset();

        if (res != CURLE_OK) {
            std::remove(destStr.c_str());
            if (outError) *outError = (res == CURLE_ABORTED_BY_CALLBACK) ? "Download cancelado" : curl_easy_strerror(res);
            return false;
        }

        m_tokenExpiresAt.store(0, std::memory_order_relaxed);
        m_rootFolderVerified = false;
        m_folderCache.clear();
        return true;
    }

    std::vector<DriveFileInfo> DriveClient::parseDriveFilesListResponse(std::string_view resp) {
        std::vector<DriveFileInfo> results;
        size_t filesPos = resp.find("\"files\"");
        size_t arrStart = (filesPos != std::string_view::npos) ? resp.find('[', filesPos) : std::string_view::npos;
        size_t arrEnd = (arrStart != std::string_view::npos) ? resp.rfind(']') : std::string_view::npos;
        if (arrStart == std::string_view::npos || arrEnd == std::string_view::npos || arrEnd <= arrStart) {
            return results;
        }

        size_t cur = arrStart + 1;
        size_t objStart = 0;
        size_t objEnd = 0;
        while (findNextJsonObjectSpan(resp, cur, arrEnd, objStart, objEnd)) {
            std::string_view obj = resp.substr(objStart, objEnd - objStart + 1);
            DriveFileInfo info;
            info.id = extractJsonString(obj, "id");
            info.name = extractJsonString(obj, "name");
            info.modifiedTime = Utils::TimeUtil::parseIso8601ToUnixTime(extractJsonString(obj, "modifiedTime"));

            std::string szStr = extractJsonString(obj, "size");
            if (!szStr.empty()) {
                info.size = static_cast<size_t>(std::strtoull(szStr.c_str(), nullptr, 10));
            }

            std::string_view appObj = extractNestedJsonObject(obj, "appProperties");
            if (!appObj.empty()) {
                std::string crcHex = extractJsonString(appObj, "crc32");
                u32 parsedCrc = 0;
                if (parseHex32(crcHex, parsedCrc)) {
                    info.appCrc32 = parsedCrc;
                    info.hasAppCrc32 = true;
                }
                std::string shaHex = extractJsonString(appObj, "sha256");
                if (Storage::Sha256::isValidSha256Hex(shaHex)) {
                    info.appSha256 = Storage::Sha256::normalizeHexLower(shaHex);
                    info.hasAppSha256 = true;
                }
                std::string uncompStr = extractJsonString(appObj, "uncompressed_size");
                if (!uncompStr.empty()) {
                    info.appUncompressedSize = static_cast<uint64_t>(std::strtoull(uncompStr.c_str(), nullptr, 10));
                }
                info.appSourceDevice = extractJsonString(appObj, "source_device");
            }

            unsigned long long tid = 0;
            if (std::sscanf(info.name.c_str(), "save_%llx.zip", &tid) == 1 ||
                std::sscanf(info.name.c_str(), "save_%llX.zip", &tid) == 1) {
                info.titleId = tid;
            }

            if (!info.id.empty() && !info.name.empty()) {
                results.push_back(std::move(info));
            }
            cur = objEnd + 1;
        }
        return results;
    }

    std::vector<DriveFileInfo> DriveClient::listDriveSaves(std::string* outError, const std::atomic<bool>* cancelToken) {
        if (!refreshAccessToken(outError, cancelToken)) {
            return {};
        }

        std::string folderId = ensureFolderExists(m_folderName, cancelToken);
        if (folderId.empty()) return {};

        std::string q = "'" + folderId + "' in parents and trashed=false";
        std::string baseUrl = "https://www.googleapis.com/drive/v3/files?q=" + urlEncode(q) +
                              "&fields=" + urlEncode("nextPageToken,files(id,name,modifiedTime,size,appProperties)") +
                              "&pageSize=100";

        std::vector<DriveFileInfo> allResults;
        std::string pageToken;
        for (int page = 0; page < 100; ++page) {
            if (cancelToken && cancelToken->load(std::memory_order_relaxed)) break;
            std::string url = baseUrl;
            if (!pageToken.empty()) {
                url += "&pageToken=" + urlEncode(pageToken);
            }
            std::string resp = httpGet(url, m_accessToken, cancelToken);
            if (resp.empty()) break;

            auto pageItems = parseDriveFilesListResponse(resp);
            for (auto& item : pageItems) {
                allResults.push_back(std::move(item));
            }

            std::string nextTok = extractNextPageToken(resp);
            if (nextTok.empty() || nextTok == pageToken) break;
            pageToken = std::move(nextTok);
        }
        return allResults;
    }

    std::vector<DriveSnapshotVersion> DriveClient::listGameVersions(
        u64 titleId,
        std::string_view accountUid,
        std::string* outError,
        const std::atomic<bool>* cancelToken
    ) {
        std::vector<DriveSnapshotVersion> versions;
        if (!refreshAccessToken(outError, cancelToken)) {
            return versions;
        }

        std::string rootFolderId = ensureFolderExists(m_folderName, cancelToken);
        char tidHex[32];
        std::snprintf(tidHex, sizeof(tidHex), "%016llX", static_cast<unsigned long long>(titleId));

        std::string titleFolderId = ensureSubFolderExists(tidHex, rootFolderId, cancelToken);
        std::string targetUid = accountUid.empty() ? "DEFAULT_ACCOUNT" : std::string(accountUid);
        std::string accountFolderId = ensureSubFolderExists(targetUid, titleFolderId, cancelToken);

        std::string q = "'" + accountFolderId + "' in parents and trashed=false";
        std::string baseUrl = "https://www.googleapis.com/drive/v3/files?q=" + urlEncode(q) +
                              "&fields=" + urlEncode("nextPageToken,files(id,name,modifiedTime,size,appProperties)") +
                              "&pageSize=100" +
                              "&orderBy=" + urlEncode("modifiedTime desc");

        std::string pageToken;
        for (int page = 0; page < 100; ++page) {
            if (cancelToken && cancelToken->load(std::memory_order_relaxed)) break;
            std::string url = baseUrl;
            if (!pageToken.empty()) {
                url += "&pageToken=" + urlEncode(pageToken);
            }

            std::string resp = httpGet(url, m_accessToken, cancelToken);
            if (resp.empty()) break;

            size_t filesPos = resp.find("\"files\"");
            size_t arrStart = (filesPos != std::string::npos) ? resp.find('[', filesPos) : std::string::npos;
            size_t arrEnd = (arrStart != std::string::npos) ? resp.rfind(']') : std::string::npos;
            size_t cur = (arrStart != std::string::npos) ? (arrStart + 1) : std::string::npos;
            size_t objStart = 0;
            size_t objEnd = 0;
            while (cur != std::string::npos && arrEnd != std::string::npos &&
                   findNextJsonObjectSpan(resp, cur, arrEnd, objStart, objEnd)) {
                std::string_view obj = std::string_view(resp).substr(objStart, objEnd - objStart + 1);
                DriveSnapshotVersion ver;
                ver.fileId = extractJsonString(obj, "id");
                ver.fileName = extractJsonString(obj, "name");
                ver.titleId = titleId;
                ver.accountUid = targetUid;
                ver.timestampUtc = Utils::TimeUtil::parseIso8601ToUnixTime(extractJsonString(obj, "modifiedTime"));

                std::string szStr = extractJsonString(obj, "size");
                if (!szStr.empty()) {
                    ver.sizeBytes = static_cast<size_t>(std::strtoull(szStr.c_str(), nullptr, 10));
                }

                std::string_view appObj = extractNestedJsonObject(obj, "appProperties");
                if (!appObj.empty()) {
                    u32 parsedAppCrc = 0;
                    if (parseHex32(extractJsonString(appObj, "crc32"), parsedAppCrc)) {
                        ver.crc32 = parsedAppCrc;
                    }
                }

                unsigned long long parsedTid = 0;
                char parsedUid[64] = {0};
                long long parsedTs = 0;
                unsigned int parsedCrc = 0;

                if (std::sscanf(ver.fileName.c_str(), "%llX_%63[^_]_%lld_%x.zip", &parsedTid, parsedUid, &parsedTs, &parsedCrc) == 4 ||
                    std::sscanf(ver.fileName.c_str(), "%llx_%63[^_]_%lld_%x.zip", &parsedTid, parsedUid, &parsedTs, &parsedCrc) == 4) {
                    ver.titleId = parsedTid;
                    ver.accountUid = parsedUid;
                    if (parsedTs > 0) ver.timestampUtc = static_cast<std::time_t>(parsedTs);
                    if (ver.crc32 == 0) ver.crc32 = parsedCrc;
                }

                ver.formattedUtcTime = Utils::TimeUtil::formatUtcDateTime(ver.timestampUtc);
                versions.push_back(std::move(ver));
                cur = objEnd + 1;
            }

            std::string nextTok = extractNextPageToken(resp);
            if (nextTok.empty() || nextTok == pageToken) break;
            pageToken = std::move(nextTok);
        }

        std::sort(versions.begin(), versions.end(), [](const DriveSnapshotVersion& a, const DriveSnapshotVersion& b) {
            return a.timestampUtc > b.timestampUtc;
        });

        return versions;
    }

} // namespace Network
