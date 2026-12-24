#include "updater.hpp"
#include "curl_session.hpp"
#include "../core/safety_guards.hpp"
#include "../storage/sha256.hpp"
#include "../utils/log.hpp"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <functional>
#include <vector>

namespace Network {

    namespace {
        constexpr const char* kFallbackNroPath = "sdmc:/switch/gdrive-sync/gdrive-sync.nro";
        constexpr const char* kGitHubLatestReleaseUrl = "https://api.github.com/repos/Lacas0010/switch-gdrive-cloud-save/releases/latest";
        constexpr uint64_t kMinValidNroSizeBytes = 65536ULL;

        bool equalsIgnoreCase(std::string_view a, std::string_view b) noexcept {
            if (a.size() != b.size()) return false;
            for (size_t i = 0; i < a.size(); ++i) {
                int ca = std::tolower(static_cast<unsigned char>(a[i]));
                int cb = std::tolower(static_cast<unsigned char>(b[i]));
                if (ca != cb) return false;
            }
            return true;
        }

        bool endsWithIgnoreCase(std::string_view s, std::string_view suffix) noexcept {
            if (s.size() < suffix.size()) return false;
            return equalsIgnoreCase(s.substr(s.size() - suffix.size()), suffix);
        }

        std::string_view trimSpaces(std::string_view s) noexcept {
            while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) {
                s.remove_prefix(1);
            }
            while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
                s.remove_suffix(1);
            }
            return s;
        }

        bool parseDecimalInt(std::string_view token, int& outVal) noexcept {
            if (token.empty() || token.size() > 6) return false;
            int val = 0;
            for (char ch : token) {
                if (ch < '0' || ch > '9') return false;
                val = val * 10 + (ch - '0');
            }
            outVal = val;
            return true;
        }

        void appendUtf8Codepoint(uint32_t cp, std::string& out) {
            if (cp == 0) return;
            if (cp < 0x80U) {
                out.push_back(static_cast<char>(cp));
            } else if (cp < 0x800U) {
                out.push_back(static_cast<char>(0xC0U | (cp >> 6)));
                out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
            } else if (cp < 0x10000U) {
                out.push_back(static_cast<char>(0xE0U | (cp >> 12)));
                out.push_back(static_cast<char>(0x80U | ((cp >> 6) & 0x3FU)));
                out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
            } else if (cp <= 0x10FFFFU) {
                out.push_back(static_cast<char>(0xF0U | (cp >> 18)));
                out.push_back(static_cast<char>(0x80U | ((cp >> 12) & 0x3FU)));
                out.push_back(static_cast<char>(0x80U | ((cp >> 6) & 0x3FU)));
                out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
            }
        }

        bool parseHex4(std::string_view s, size_t pos, uint32_t& outVal) noexcept {
            if (pos + 4 > s.size()) return false;
            uint32_t val = 0;
            for (size_t i = 0; i < 4; ++i) {
                char c = s[pos + i];
                val <<= 4;
                if (c >= '0' && c <= '9') val |= static_cast<uint32_t>(c - '0');
                else if (c >= 'a' && c <= 'f') val |= static_cast<uint32_t>(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') val |= static_cast<uint32_t>(c - 'A' + 10);
                else return false;
            }
            outVal = val;
            return true;
        }

        bool skipJsonWhitespace(std::string_view json, size_t& pos) noexcept {
            while (pos < json.size()) {
                unsigned char c = static_cast<unsigned char>(json[pos]);
                if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                    ++pos;
                } else {
                    break;
                }
            }
            return pos < json.size();
        }

        bool parseJsonString(std::string_view json, size_t& pos, std::string& out) {
            out.clear();
            if (pos >= json.size() || json[pos] != '"') return false;
            ++pos;

            while (pos < json.size()) {
                char c = json[pos++];
                if (c == '"') {
                    return true;
                }
                if (c == '\\') {
                    if (pos >= json.size()) return false;
                    char esc = json[pos++];
                    switch (esc) {
                        case '"':  out.push_back('"'); break;
                        case '\\': out.push_back('\\'); break;
                        case '/':  out.push_back('/'); break;
                        case 'b':  out.push_back('\b'); break;
                        case 'f':  out.push_back('\f'); break;
                        case 'n':  out.push_back('\n'); break;
                        case 'r':  out.push_back('\r'); break;
                        case 't':  out.push_back('\t'); break;
                        case 'u': {
                            uint32_t cp = 0;
                            if (parseHex4(json, pos, cp)) {
                                pos += 4;
                                if (cp >= 0xD800U && cp <= 0xDBFFU &&
                                    pos + 6 <= json.size() && json[pos] == '\\' && json[pos + 1] == 'u') {
                                    uint32_t low = 0;
                                    if (parseHex4(json, pos + 2, low) && low >= 0xDC00U && low <= 0xDFFFU) {
                                        pos += 6;
                                        cp = 0x10000U + (((cp - 0xD800U) << 10) | (low - 0xDC00U));
                                    }
                                }
                                appendUtf8Codepoint(cp, out);
                            }
                            break;
                        }
                        default:
                            out.push_back(esc);
                            break;
                    }
                } else {
                    out.push_back(c);
                }
            }
            return false;
        }

        bool skipJsonValue(std::string_view json, size_t& pos) {
            if (!skipJsonWhitespace(json, pos)) return false;
            char c = json[pos];
            if (c == '"') {
                std::string dummy;
                return parseJsonString(json, pos, dummy);
            }
            if (c == '{' || c == '[') {
                int objDepth = 0;
                int arrDepth = 0;
                while (pos < json.size()) {
                    char ch = json[pos];
                    if (ch == '"') {
                        std::string dummy;
                        if (!parseJsonString(json, pos, dummy)) return false;
                        continue;
                    }
                    if (ch == '{') ++objDepth;
                    else if (ch == '}') --objDepth;
                    else if (ch == '[') ++arrDepth;
                    else if (ch == ']') --arrDepth;
                    ++pos;
                    if (objDepth == 0 && arrDepth == 0) {
                        return true;
                    }
                    if (objDepth < 0 || arrDepth < 0) {
                        return false;
                    }
                }
                return false;
            }
            while (pos < json.size()) {
                char ch = json[pos];
                if (ch == ',' || ch == '}' || ch == ']' ||
                    std::isspace(static_cast<unsigned char>(ch))) {
                    break;
                }
                ++pos;
            }
            return true;
        }

        bool parseJsonBool(std::string_view json, size_t& pos, bool& outVal) {
            if (!skipJsonWhitespace(json, pos)) return false;
            if (json.substr(pos, 4) == "true") {
                outVal = true;
                pos += 4;
                return true;
            }
            if (json.substr(pos, 5) == "false") {
                outVal = false;
                pos += 5;
                return true;
            }
            return skipJsonValue(json, pos);
        }

        bool parseJsonUint64(std::string_view json, size_t& pos, uint64_t& outVal) {
            if (!skipJsonWhitespace(json, pos)) return false;
            if (json[pos] == '"') {
                std::string dummy;
                return parseJsonString(json, pos, dummy);
            }
            uint64_t val = 0;
            size_t digits = 0;
            while (pos < json.size() && json[pos] >= '0' && json[pos] <= '9') {
                val = val * 10ULL + static_cast<uint64_t>(json[pos] - '0');
                ++digits;
                ++pos;
            }
            if (digits == 0) {
                return skipJsonValue(json, pos);
            }
            outVal = val;
            return true;
        }

        bool isWordCharAscii(unsigned char c) noexcept {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c >= 0x80U;
        }

        std::string filterValidUtf8Text(std::string_view raw, size_t maxChars) {
            std::string out;
            out.reserve(std::min<size_t>(raw.size(), maxChars));
            size_t i = 0;
            while (i < raw.size() && out.size() < maxChars) {
                unsigned char c = static_cast<unsigned char>(raw[i]);
                if (c == '\r') {
                    ++i;
                    continue;
                }
                if (c == '\n') {
                    out.push_back('\n');
                    ++i;
                    continue;
                }
                if (c == '\t') {
                    out.push_back(' ');
                    ++i;
                    continue;
                }
                if (c < 0x20U) {
                    ++i;
                    continue;
                }
                if (c < 0x80U) {
                    out.push_back(static_cast<char>(c));
                    ++i;
                } else if ((c & 0xE0U) == 0xC0U && i + 1 < raw.size() &&
                           (static_cast<unsigned char>(raw[i + 1]) & 0xC0U) == 0x80U) {
                    if (out.size() + 2 > maxChars) break;
                    out.push_back(raw[i]);
                    out.push_back(raw[i + 1]);
                    i += 2;
                } else if ((c & 0xF0U) == 0xE0U && i + 2 < raw.size() &&
                           (static_cast<unsigned char>(raw[i + 1]) & 0xC0U) == 0x80U &&
                           (static_cast<unsigned char>(raw[i + 2]) & 0xC0U) == 0x80U) {
                    if (out.size() + 3 > maxChars) break;
                    out.push_back(raw[i]);
                    out.push_back(raw[i + 1]);
                    out.push_back(raw[i + 2]);
                    i += 3;
                } else if ((c & 0xF8U) == 0xF0U && i + 3 < raw.size() &&
                           (static_cast<unsigned char>(raw[i + 1]) & 0xC0U) == 0x80U &&
                           (static_cast<unsigned char>(raw[i + 2]) & 0xC0U) == 0x80U &&
                           (static_cast<unsigned char>(raw[i + 3]) & 0xC0U) == 0x80U) {
                    if (out.size() + 4 > maxChars) break;
                    out.push_back(raw[i]);
                    out.push_back(raw[i + 1]);
                    out.push_back(raw[i + 2]);
                    out.push_back(raw[i + 3]);
                    i += 4;
                } else {
                    ++i;
                }
            }
            return out;
        }

        bool isHorizontalRuleLine(std::string_view trimmed) noexcept {
            if (trimmed.size() < 3) return false;
            char marker = trimmed.front();
            if (marker != '-' && marker != '*' && marker != '_') return false;
            size_t count = 0;
            for (char c : trimmed) {
                if (c == ' ') continue;
                if (c != marker) return false;
                ++count;
            }
            return count >= 3;
        }

        std::string stripInlineMarkdown(std::string_view line) {
            std::string step1;
            step1.reserve(line.size());

            // 1. Links [texto](url) e imagens ![alt](url) -> texto / alt; remove backticks
            size_t i = 0;
            while (i < line.size()) {
                if (line[i] == '\\' && i + 1 < line.size()) {
                    char nextC = line[i + 1];
                    if (nextC == '*' || nextC == '_' || nextC == '`' || nextC == '[' || nextC == ']' || nextC == '#') {
                        step1.push_back(nextC);
                        i += 2;
                        continue;
                    }
                }
                if (line[i] == '`') {
                    ++i;
                    continue;
                }
                bool isImage = (line[i] == '!' && i + 1 < line.size() && line[i + 1] == '[');
                if (isImage || line[i] == '[') {
                    size_t labelStart = isImage ? (i + 2) : (i + 1);
                    size_t closeBracket = line.find(']', labelStart);
                    if (closeBracket != std::string_view::npos &&
                        closeBracket + 1 < line.size() &&
                        line[closeBracket + 1] == '(') {
                        size_t closeParen = line.find(')', closeBracket + 2);
                        if (closeParen != std::string_view::npos) {
                            step1.append(line.substr(labelStart, closeBracket - labelStart));
                            i = closeParen + 1;
                            continue;
                        }
                    }
                }
                step1.push_back(line[i]);
                ++i;
            }

            // 2. Negrito (** / __) e itálico (* / _), preservando snake_case
            std::string step2;
            step2.reserve(step1.size());
            i = 0;
            while (i < step1.size()) {
                char c = step1[i];
                if (c == '*' || c == '_') {
                    if (i + 1 < step1.size() && step1[i + 1] == c) {
                        size_t closePos = step1.find(std::string(2, c), i + 2);
                        if (closePos != std::string::npos) {
                            step2.append(stripInlineMarkdown(std::string_view(step1).substr(i + 2, closePos - (i + 2))));
                            i = closePos + 2;
                            continue;
                        }
                        i += 2;
                        continue;
                    }

                    bool prevWord = (!step2.empty() && isWordCharAscii(static_cast<unsigned char>(step2.back())));
                    if (!prevWord) {
                        size_t closePos = i + 1;
                        while (closePos < step1.size()) {
                            if (step1[closePos] == c) {
                                bool nextWord = (closePos + 1 < step1.size() &&
                                                 isWordCharAscii(static_cast<unsigned char>(step1[closePos + 1])));
                                if (!nextWord) {
                                    break;
                                }
                            }
                            ++closePos;
                        }
                        if (closePos < step1.size() && closePos > i + 1) {
                            step2.append(std::string_view(step1).substr(i + 1, closePos - (i + 1)));
                            i = closePos + 1;
                            continue;
                        }
                    }
                }
                step2.push_back(c);
                ++i;
            }

            return step2;
        }

        std::string sanitizeReleaseNotes(std::string_view raw) {
            return Updater::formatReleaseNotes(raw, 4096);
        }

        struct ParsedAsset {
            std::string name;
            std::string url;
            uint64_t size = 0;
        };

        void parseAssetsArray(
            std::string_view json,
            size_t& pos,
            ParsedAsset& outBestAsset,
            ParsedAsset& outChecksumAsset
        ) {
            if (!skipJsonWhitespace(json, pos) || json[pos] != '[') {
                skipJsonValue(json, pos);
                return;
            }
            ++pos;

            std::vector<ParsedAsset> parsedAssets;
            while (skipJsonWhitespace(json, pos)) {
                if (json[pos] == ']') {
                    ++pos;
                    break;
                }
                if (json[pos] == ',') {
                    ++pos;
                    continue;
                }
                if (json[pos] != '{') {
                    if (!skipJsonValue(json, pos)) return;
                    continue;
                }

                ++pos;
                ParsedAsset current;
                while (skipJsonWhitespace(json, pos)) {
                    if (json[pos] == '}') {
                        ++pos;
                        break;
                    }
                    if (json[pos] == ',') {
                        ++pos;
                        continue;
                    }
                    std::string key;
                    if (!parseJsonString(json, pos, key)) return;
                    if (!skipJsonWhitespace(json, pos) || json[pos] != ':') return;
                    ++pos;
                    if (!skipJsonWhitespace(json, pos)) return;

                    if (key == "name" && json[pos] == '"') {
                        parseJsonString(json, pos, current.name);
                    } else if (key == "browser_download_url" && json[pos] == '"') {
                        parseJsonString(json, pos, current.url);
                    } else if (key == "size") {
                        parseJsonUint64(json, pos, current.size);
                    } else {
                        if (!skipJsonValue(json, pos)) return;
                    }
                }

                if (!current.name.empty() && !current.url.empty()) {
                    parsedAssets.push_back(std::move(current));
                }
            }

            bool hasPreferredExact = false;
            for (const auto& asset : parsedAssets) {
                if (endsWithIgnoreCase(asset.name, ".nro")) {
                    bool isExactMatch = equalsIgnoreCase(asset.name, "gdrive-sync.nro");
                    if (isExactMatch || (!hasPreferredExact && outBestAsset.url.empty())) {
                        outBestAsset = asset;
                        if (isExactMatch) hasPreferredExact = true;
                    }
                }
            }

            if (!outBestAsset.name.empty()) {
                const std::string expectedChecksumName = outBestAsset.name + ".sha256";
                for (const auto& asset : parsedAssets) {
                    if (equalsIgnoreCase(asset.name, expectedChecksumName)) {
                        outChecksumAsset = asset;
                        break;
                    }
                }
            }
        }

        bool fileExists(const char* path) noexcept {
            auto fp = Core::openFile(path, "rb");
            return static_cast<bool>(fp);
        }

#if defined(HAS_LIBCURL_HEADER) && !defined(UPDATER_NO_CURL)
        struct UpdaterCurlContext {
            const std::atomic<bool>* cancelToken = nullptr;
            std::function<void(uint64_t, uint64_t)> onProgress;
        };

        int updaterXferCallback(
            void* clientp,
            curl_off_t dltotal,
            curl_off_t dlnow,
            curl_off_t ultotal,
            curl_off_t ulnow
        ) {
            (void)ultotal;
            (void)ulnow;
            auto* ctx = static_cast<UpdaterCurlContext*>(clientp);
            if (!ctx) return 0;

            if (ctx->cancelToken && ctx->cancelToken->load(std::memory_order_relaxed)) {
                return 1;
            }
            if (ctx->onProgress) {
                uint64_t nowBytes = (dlnow > 0) ? static_cast<uint64_t>(dlnow) : 0ULL;
                uint64_t totBytes = (dltotal > 0) ? static_cast<uint64_t>(dltotal) : 0ULL;
                ctx->onProgress(nowBytes, totBytes);
            }
            return 0;
        }

        size_t updaterStringWriteCallback(void* contents, size_t size, size_t nmemb, void* userp) {
            size_t total = size * nmemb;
            auto* s = static_cast<std::string*>(userp);
            if (s && contents && total > 0) {
                s->append(static_cast<const char*>(contents), total);
            }
            return total;
        }

        struct BoundedStringTarget {
            std::string* data = nullptr;
            size_t maxBytes = Updater::kMaxChecksumFileBytes;
        };

        size_t updaterBoundedStringWriteCallback(void* contents, size_t size, size_t nmemb, void* userp) {
            const size_t total = size * nmemb;
            auto* target = static_cast<BoundedStringTarget*>(userp);
            if (!target || !target->data) return 0;
            if (target->data->size() + total > target->maxBytes) {
                return 0;
            }
            if (contents && total > 0) {
                target->data->append(static_cast<const char*>(contents), total);
            }
            return total;
        }

        size_t updaterFileWriteCallback(void* contents, size_t size, size_t nmemb, void* userp) {
            size_t total = size * nmemb;
            auto* fp = static_cast<FILE*>(userp);
            if (fp && contents && total > 0) {
                return std::fwrite(contents, 1, total, fp);
            }
            return 0;
        }

        bool configureCurlCommon(
            CURL* curl,
            const std::string& userAgent,
            UpdaterCurlContext* ctx,
            std::string& outError
        ) {
            if (!applyReusableCurlDefaults(curl, &outError)) {
                return false;
            }
            curl_easy_setopt(curl, CURLOPT_USERAGENT, userAgent.c_str());
            curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
            curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
            curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
            curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
            curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 15L);
            curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, updaterXferCallback);
            curl_easy_setopt(curl, CURLOPT_XFERINFODATA, ctx);
            curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
            return true;
        }
#endif
    } // namespace

    Updater::Updater(std::string targetNroPath, std::string currentVersion)
        : m_targetNroPath(std::move(targetNroPath)),
          m_currentVersion(std::move(currentVersion)),
          m_isBusy(false),
          m_cancelRequested(false) {
        if (m_targetNroPath.empty()) {
            m_targetNroPath = kFallbackNroPath;
        }
        if (m_currentVersion.empty()) {
            m_currentVersion = Core::kAppVersion;
        }
    }

    Updater::~Updater() {
        m_cancelRequested.store(true, std::memory_order_relaxed);
        if (m_workerThread.joinable()) {
            m_workerThread.join();
        }
    }

    void Updater::poll() {
        if (!m_isBusy.load(std::memory_order_relaxed) && m_workerThread.joinable()) {
            m_workerThread.join();
        }
    }

    void Updater::requestCancel() noexcept {
        m_cancelRequested.store(true, std::memory_order_relaxed);
    }

    UpdateProgress Updater::getProgress() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_progress;
    }

    void Updater::setState(UpdateState state, std::string_view statusDetail, std::string_view errorMsg) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_progress.state = state;
        m_progress.statusDetail.assign(statusDetail.data(), statusDetail.size());
        m_progress.errorMessage.assign(errorMsg.data(), errorMsg.size());
    }

    void Updater::updateTransferProgress(uint64_t downloaded, uint64_t total) noexcept {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_progress.bytesDownloaded = downloaded;
        if (total > 0) {
            m_progress.totalBytes = total;
        }
    }

    bool Updater::startCheckAsync(bool manual) {
        if (m_isBusy.load(std::memory_order_relaxed)) return false;
        poll();

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_progress = UpdateProgress{};
            m_progress.state = UpdateState::CHECKING;
            m_progress.checkWasManual = manual;
            m_progress.statusDetail = "Consultando GitHub Releases...";
        }

        m_cancelRequested.store(false, std::memory_order_relaxed);
        m_isBusy.store(true, std::memory_order_relaxed);
        m_workerThread = std::thread(&Updater::checkWorker, this, manual);
        return true;
    }

    bool Updater::startDownloadAndApplyAsync() {
        if (m_isBusy.load(std::memory_order_relaxed)) return false;
        poll();

        ReleaseInfo relCopy;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (!m_progress.release.valid || m_progress.release.downloadUrl.empty()) {
                return false;
            }
            relCopy = m_progress.release;
            m_progress.state = UpdateState::DOWNLOADING;
            m_progress.bytesDownloaded = 0;
            m_progress.totalBytes = relCopy.assetSize;
            m_progress.errorMessage.clear();
            m_progress.statusDetail = "Iniciando download...";
        }

        m_cancelRequested.store(false, std::memory_order_relaxed);
        m_isBusy.store(true, std::memory_order_relaxed);
        m_workerThread = std::thread(&Updater::downloadWorker, this, std::move(relCopy));
        return true;
    }

    void Updater::checkWorker(bool manual) {
        auto finishGuard = Core::makeScopeGuard([this]() {
            m_isBusy.store(false, std::memory_order_relaxed);
        });

#if defined(HAS_LIBCURL_HEADER) && !defined(UPDATER_NO_CURL)
        Core::UniqueCurl curl(curl_easy_init());
        if (!curl) {
            if (manual) {
                setState(UpdateState::FAILED, "Erro ao inicializar cliente HTTP.", "Falha ao inicializar libcurl.");
            } else {
                Utils::Logger::log("UPDATER", "Checagem de boot abortada: falha ao inicializar curl.");
                setState(UpdateState::IDLE, "");
            }
            return;
        }

        std::string jsonResponse;
        std::string userAgent = "gdrive-sync/" + m_currentVersion;
        UpdaterCurlContext curlCtx;
        curlCtx.cancelToken = &m_cancelRequested;

        curl_easy_setopt(curl.get(), CURLOPT_URL, kGitHubLatestReleaseUrl);
        curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, updaterStringWriteCallback);
        curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &jsonResponse);

        Core::UniqueCurlSlist headers;
        headers.reset(curl_slist_append(headers.release(), "Accept: application/vnd.github+json"));
        curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, headers.get());

        std::string tlsErr;
        if (!configureCurlCommon(curl.get(), userAgent, &curlCtx, tlsErr)) {
            Utils::Logger::log("UPDATER", ("Checagem TLS abortada (fail-closed): " + tlsErr).c_str());
            if (manual) {
                setState(UpdateState::FAILED, "Erro na configuração TLS.", tlsErr);
            } else {
                setState(UpdateState::IDLE, "");
            }
            return;
        }

        CURLcode res = curl_easy_perform(curl.get());
        long httpCode = 0;
        curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &httpCode);

        if (m_cancelRequested.load(std::memory_order_relaxed)) {
            setState(UpdateState::CANCELLED, "Verificação cancelada.");
            return;
        }

        if (res != CURLE_OK || httpCode < 200 || httpCode >= 300 || jsonResponse.empty()) {
            char msgBuf[128];
            std::snprintf(msgBuf, sizeof(msgBuf), "Falha ao consultar GitHub Releases (HTTP %ld, curl %d).", httpCode, static_cast<int>(res));
            Utils::Logger::log("UPDATER", msgBuf);
            if (manual) {
                setState(UpdateState::FAILED, "Não foi possível verificar atualizações.", msgBuf);
            } else {
                setState(UpdateState::IDLE, "");
            }
            return;
        }

        ReleaseInfo parsed = parseGitHubReleaseJson(jsonResponse);
        if (!parsed.valid) {
            Utils::Logger::log("UPDATER", "Nenhuma release estável com asset .nro válido encontrada.");
            if (manual) {
                setState(UpdateState::UP_TO_DATE, "Nenhuma atualização estável disponível.");
            } else {
                setState(UpdateState::IDLE, "");
            }
            return;
        }

        if (isNewerVersion(m_currentVersion, parsed.tagName)) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_progress.release = std::move(parsed);
            m_progress.state = UpdateState::UPDATE_AVAILABLE;
            m_progress.totalBytes = m_progress.release.assetSize;
            m_progress.statusDetail = "Nova versão disponível para download.";
            Utils::Logger::log("UPDATER", ("Nova versão detectada: " + m_progress.release.tagName).c_str());
        } else {
            if (manual) {
                setState(UpdateState::UP_TO_DATE, "Você já está na versão mais recente.");
            } else {
                setState(UpdateState::IDLE, "");
            }
        }
#else
        if (manual) {
            setState(UpdateState::FAILED, "libcurl indisponível neste ambiente.", "Suporte a rede desativado na compilação.");
        } else {
            setState(UpdateState::IDLE, "");
        }
#endif
    }

    void Updater::downloadWorker(ReleaseInfo release) {
        Core::AutoSleepGuard sleepGuard;
        auto finishGuard = Core::makeScopeGuard([this]() {
            m_isBusy.store(false, std::memory_order_relaxed);
        });

#if defined(HAS_LIBCURL_HEADER) && !defined(UPDATER_NO_CURL)
        if (release.checksumDownloadUrl.empty()) {
            const std::string err = "Asset de checksum SHA-256 (" + release.assetName + ".sha256) ausente na release.";
            Utils::Logger::log("UPDATER", err.c_str());
            setState(UpdateState::FAILED, "Checksum SHA-256 ausente na release.", err);
            return;
        }
        if (release.checksumAssetSize > kMaxChecksumFileBytes) {
            const std::string err = "Arquivo de checksum SHA-256 excede o limite de segurança (4 KB).";
            Utils::Logger::log("UPDATER", err.c_str());
            setState(UpdateState::FAILED, "Arquivo .sha256 inválido.", err);
            return;
        }

        std::string checksumContent;
        {
            setState(UpdateState::DOWNLOADING, "Baixando assinatura SHA-256...");
            Core::UniqueCurl curlSha(curl_easy_init());
            if (!curlSha) {
                setState(UpdateState::FAILED, "Erro ao inicializar download.", "Falha ao inicializar libcurl.");
                return;
            }

            std::string userAgent = "gdrive-sync/" + m_currentVersion;
            UpdaterCurlContext shaCurlCtx;
            shaCurlCtx.cancelToken = &m_cancelRequested;

            BoundedStringTarget boundedDst{&checksumContent, kMaxChecksumFileBytes};
            curl_easy_setopt(curlSha.get(), CURLOPT_URL, release.checksumDownloadUrl.c_str());
            curl_easy_setopt(curlSha.get(), CURLOPT_WRITEFUNCTION, updaterBoundedStringWriteCallback);
            curl_easy_setopt(curlSha.get(), CURLOPT_WRITEDATA, &boundedDst);
            std::string tlsErr;
            if (!configureCurlCommon(curlSha.get(), userAgent, &shaCurlCtx, tlsErr)) {
                Utils::Logger::log("UPDATER", ("Download .sha256 abortado (TLS fail-closed): " + tlsErr).c_str());
                setState(UpdateState::FAILED, "Erro na configuração TLS.", tlsErr);
                return;
            }

            CURLcode shaRes = curl_easy_perform(curlSha.get());
            long shaHttpCode = 0;
            curl_easy_getinfo(curlSha.get(), CURLINFO_RESPONSE_CODE, &shaHttpCode);

            if (m_cancelRequested.load(std::memory_order_relaxed)) {
                setState(UpdateState::CANCELLED, "Atualização cancelada pelo usuário.");
                return;
            }
            if (shaRes != CURLE_OK || shaHttpCode < 200 || shaHttpCode >= 300 || checksumContent.empty()) {
                char errBuf[128];
                std::snprintf(errBuf, sizeof(errBuf), "Falha ao baixar checksum SHA-256 (HTTP %ld, curl %d).",
                              shaHttpCode, static_cast<int>(shaRes));
                Utils::Logger::log("UPDATER", errBuf);
                setState(UpdateState::FAILED, "Erro ao baixar checksum SHA-256.", errBuf);
                return;
            }

            std::string preParsedSha;
            if (!parseSha256ChecksumText(checksumContent, release.assetName, preParsedSha)) {
                const std::string err = "Arquivo de checksum SHA-256 malformado ou inválido.";
                Utils::Logger::log("UPDATER", err.c_str());
                setState(UpdateState::FAILED, "Checksum SHA-256 inválido.", err);
                return;
            }
        }

        std::string tmpPath = m_targetNroPath + ".tmp";
        std::remove(tmpPath.c_str());

        {
            Core::UniqueFile fp = Core::openFile(tmpPath.c_str(), "wb");
            if (!fp) {
                std::string err = "Não foi possível criar arquivo temporário: " + tmpPath;
                Utils::Logger::log("UPDATER", err.c_str());
                setState(UpdateState::FAILED, "Erro de escrita no cartão SD.", err);
                return;
            }

            Core::UniqueCurl curl(curl_easy_init());
            if (!curl) {
                fp.reset();
                std::remove(tmpPath.c_str());
                setState(UpdateState::FAILED, "Erro ao inicializar download.", "Falha ao inicializar libcurl.");
                return;
            }

            std::string userAgent = "gdrive-sync/" + m_currentVersion;
            UpdaterCurlContext curlCtx;
            curlCtx.cancelToken = &m_cancelRequested;
            curlCtx.onProgress = [this](uint64_t downloaded, uint64_t total) {
                updateTransferProgress(downloaded, total);
            };

            curl_easy_setopt(curl.get(), CURLOPT_URL, release.downloadUrl.c_str());
            curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, updaterFileWriteCallback);
            curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, fp.get());
            std::string tlsErr;
            if (!configureCurlCommon(curl.get(), userAgent, &curlCtx, tlsErr)) {
                fp.reset();
                std::remove(tmpPath.c_str());
                Utils::Logger::log("UPDATER", ("Download .nro abortado (TLS fail-closed): " + tlsErr).c_str());
                setState(UpdateState::FAILED, "Erro na configuração TLS.", tlsErr);
                return;
            }

            CURLcode res = curl_easy_perform(curl.get());
            long httpCode = 0;
            curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &httpCode);

            fp.reset();

            if (m_cancelRequested.load(std::memory_order_relaxed)) {
                std::remove(tmpPath.c_str());
                setState(UpdateState::CANCELLED, "Atualização cancelada pelo usuário.");
                return;
            }

            if (res != CURLE_OK || httpCode < 200 || httpCode >= 300) {
                std::remove(tmpPath.c_str());
                char errBuf[128];
                std::snprintf(errBuf, sizeof(errBuf), "Falha no download da release (HTTP %ld, curl %d).", httpCode, static_cast<int>(res));
                Utils::Logger::log("UPDATER", errBuf);
                setState(UpdateState::FAILED, "Erro ao baixar nova versão.", errBuf);
                return;
            }
        }

        setState(UpdateState::VALIDATING, "Validando pacote NRO e SHA-256...");
        std::string valErr;
        if (!validateNroFileWithChecksum(
                tmpPath,
                release.assetSize,
                checksumContent,
                release.assetName,
                valErr,
                &m_cancelRequested
            )) {
            std::remove(tmpPath.c_str());
            if (m_cancelRequested.load(std::memory_order_relaxed)) {
                setState(UpdateState::CANCELLED, "Atualização cancelada pelo usuário.");
                return;
            }
            Utils::Logger::log("UPDATER", ("Validação NRO0/SHA-256 falhou: " + valErr).c_str());
            setState(UpdateState::FAILED, "Arquivo baixado inválido.", valErr);
            return;
        }

        setState(UpdateState::APPLYING, "Aplicando atualização e reiniciando...");
        std::string repErr;
        std::function<void()> releaseRomfs = []() {};
        std::function<void()> reopenRomfs = []() {};
#ifdef __SWITCH__
        bool romfsReleased = false;
        releaseRomfs = [&romfsReleased]() { romfsReleased = R_SUCCEEDED(romfsUnmount("romfs")); };
        reopenRomfs = [&romfsReleased]() {
            if (romfsReleased && R_FAILED(romfsMountSelf("romfs"))) {
                Utils::Logger::log("UPDATER", "romfs não pôde ser reaberto; reabra o aplicativo.");
            }
        };
#endif
        if (!replaceRunningExecutable(m_targetNroPath, tmpPath, releaseRomfs, reopenRomfs, repErr)) {
            Utils::Logger::log("UPDATER", ("Substituição atômica falhou: " + repErr).c_str());
            setState(UpdateState::FAILED, "Falha ao substituir binário .nro.", repErr);
            return;
        }

        Utils::Logger::log("UPDATER", ("Binário atualizado com sucesso para " + release.tagName).c_str());

#ifdef __SWITCH__
        if (envHasNextLoad()) {
            std::string args = "\"" + m_targetNroPath + "\"";
            Result envRc = envSetNextLoad(m_targetNroPath.c_str(), args.c_str());
            if (R_SUCCEEDED(envRc)) {
                setState(UpdateState::READY_TO_RELOAD, "Aplicando atualização e reiniciando...");
                return;
            }
            Utils::Logger::log("UPDATER", "envSetNextLoad falhou; solicitando reinício manual.");
        }
#endif
        setState(UpdateState::COMPLETED_MANUAL_RESTART, "Atualização instalada com sucesso. Reabra o aplicativo pelo Homebrew Menu.");
#else
        (void)release;
        setState(UpdateState::FAILED, "libcurl indisponível neste ambiente.", "Download desabilitado sem libcurl.");
#endif
    }

    std::string Updater::resolveExecutablePath(const char* argv0) {
        if (!argv0 || argv0[0] == '\0') {
            return kFallbackNroPath;
        }

        std::string_view raw = trimSpaces(std::string_view(argv0));
        if (raw.size() >= 2 && ((raw.front() == '"' && raw.back() == '"') || (raw.front() == '\'' && raw.back() == '\''))) {
            raw.remove_prefix(1);
            raw.remove_suffix(1);
            raw = trimSpaces(raw);
        }

        if (raw.size() <= 4 || !endsWithIgnoreCase(raw, ".nro")) {
            return kFallbackNroPath;
        }

        if (raw.front() == '/') {
            return std::string("sdmc:") + std::string(raw);
        }
        return std::string(raw);
    }

    SemVer Updater::parseSemVer(std::string_view versionStr) noexcept {
        std::string_view s = trimSpaces(versionStr);
        if (!s.empty() && (s.front() == 'v' || s.front() == 'V')) {
            s.remove_prefix(1);
        }

        size_t suffixPos = s.find_first_of("-+");
        if (suffixPos != std::string_view::npos) {
            s = s.substr(0, suffixPos);
        }

        if (s.empty()) return SemVer{};

        size_t dot1 = s.find('.');
        if (dot1 == std::string_view::npos) return SemVer{};

        size_t dot2 = s.find('.', dot1 + 1);
        std::string_view majSv = s.substr(0, dot1);
        std::string_view minSv;
        std::string_view patSv = "0";

        if (dot2 == std::string_view::npos) {
            minSv = s.substr(dot1 + 1);
        } else {
            if (s.find('.', dot2 + 1) != std::string_view::npos) {
                return SemVer{};
            }
            minSv = s.substr(dot1 + 1, dot2 - dot1 - 1);
            patSv = s.substr(dot2 + 1);
        }

        SemVer parsed{};
        if (!parseDecimalInt(majSv, parsed.major) ||
            !parseDecimalInt(minSv, parsed.minor) ||
            !parseDecimalInt(patSv, parsed.patch)) {
            return SemVer{};
        }
        parsed.valid = true;
        return parsed;
    }

    bool Updater::isNewerVersion(std::string_view currentVersion, std::string_view remoteVersion) noexcept {
        SemVer cur = parseSemVer(currentVersion);
        SemVer rem = parseSemVer(remoteVersion);
        if (!cur.valid || !rem.valid) return false;

        if (rem.major != cur.major) return rem.major > cur.major;
        if (rem.minor != cur.minor) return rem.minor > cur.minor;
        return rem.patch > cur.patch;
    }

    ReleaseInfo Updater::parseGitHubReleaseJson(std::string_view json) {
        ReleaseInfo info;
        size_t pos = 0;
        if (!skipJsonWhitespace(json, pos) || json[pos] != '{') {
            return info;
        }
        ++pos;

        ParsedAsset bestAsset;
        ParsedAsset checksumAsset;
        while (skipJsonWhitespace(json, pos)) {
            if (json[pos] == '}') {
                break;
            }
            if (json[pos] == ',') {
                ++pos;
                continue;
            }

            std::string key;
            if (!parseJsonString(json, pos, key)) break;
            if (!skipJsonWhitespace(json, pos) || json[pos] != ':') break;
            ++pos;
            if (!skipJsonWhitespace(json, pos)) break;

            if (key == "tag_name" && json[pos] == '"') {
                parseJsonString(json, pos, info.tagName);
            } else if (key == "html_url" && json[pos] == '"') {
                parseJsonString(json, pos, info.htmlUrl);
            } else if (key == "body" && json[pos] == '"') {
                std::string rawBody;
                parseJsonString(json, pos, rawBody);
                info.releaseNotes = sanitizeReleaseNotes(rawBody);
            } else if (key == "draft") {
                parseJsonBool(json, pos, info.draft);
            } else if (key == "prerelease") {
                parseJsonBool(json, pos, info.prerelease);
            } else if (key == "assets" && json[pos] == '[') {
                parseAssetsArray(json, pos, bestAsset, checksumAsset);
            } else {
                if (!skipJsonValue(json, pos)) break;
            }
        }

        info.assetName = std::move(bestAsset.name);
        info.downloadUrl = std::move(bestAsset.url);
        info.assetSize = bestAsset.size;
        info.checksumAssetName = std::move(checksumAsset.name);
        info.checksumDownloadUrl = std::move(checksumAsset.url);
        info.checksumAssetSize = checksumAsset.size;

        info.valid = !info.draft &&
                     !info.prerelease &&
                     !info.tagName.empty() &&
                     !info.downloadUrl.empty();
        return info;
    }

    std::string Updater::formatReleaseNotes(std::string_view raw, size_t maxChars) {
        if (raw.empty() || maxChars == 0) return "";
        std::string filtered = filterValidUtf8Text(raw, maxChars * 2);

        std::string out;
        out.reserve(std::min<size_t>(filtered.size(), maxChars));

        bool pendingBlank = false;
        size_t pos = 0;
        while (pos < filtered.size() && out.size() < maxChars) {
            size_t nl = filtered.find('\n', pos);
            std::string_view rawLine = (nl == std::string_view::npos)
                ? std::string_view(filtered).substr(pos)
                : std::string_view(filtered).substr(pos, nl - pos);
            pos = (nl == std::string_view::npos) ? filtered.size() : (nl + 1);

            std::string_view trimmed = trimSpaces(rawLine);
            if (trimmed.empty()) {
                if (!out.empty()) {
                    pendingBlank = true;
                }
                continue;
            }

            if (isHorizontalRuleLine(trimmed)) {
                if (!out.empty()) {
                    pendingBlank = true;
                }
                continue;
            }

            std::string formattedLine;
            // Remove cabeçalhos Markdown (#, ##, ###) mantendo título limpo
            if (trimmed.front() == '#') {
                size_t hashes = 0;
                while (hashes < trimmed.size() && trimmed[hashes] == '#') {
                    ++hashes;
                }
                if (hashes < trimmed.size() && trimmed[hashes] == ' ') {
                    std::string_view heading = trimSpaces(trimmed.substr(hashes));
                    while (!heading.empty() && heading.back() == '#') {
                        heading.remove_suffix(1);
                    }
                    formattedLine = stripInlineMarkdown(trimSpaces(heading));
                } else {
                    formattedLine = stripInlineMarkdown(trimmed);
                }
            } else if (trimmed.size() >= 2 &&
                       (trimmed[0] == '-' || trimmed[0] == '*' || trimmed[0] == '+') &&
                       trimmed[1] == ' ') {
                formattedLine = "\xE2\x80\xA2 " + stripInlineMarkdown(trimSpaces(trimmed.substr(2)));
            } else if (trimmed.front() == '>') {
                std::string_view quote = trimSpaces(trimmed.substr(1));
                formattedLine = stripInlineMarkdown(quote);
            } else {
                formattedLine = stripInlineMarkdown(trimmed);
            }

            if (formattedLine.empty()) {
                continue;
            }

            if (!out.empty()) {
                size_t sepLen = pendingBlank ? 2U : 1U;
                if (out.size() + sepLen >= maxChars) break;
                out.append(sepLen, '\n');
            }
            pendingBlank = false;
            size_t avail = maxChars - out.size();
            if (formattedLine.size() > avail) {
                // Evita cortar caractere UTF-8 ao meio no limite
                size_t cut = avail;
                while (cut > 0 && (static_cast<unsigned char>(formattedLine[cut]) & 0xC0U) == 0x80U) {
                    --cut;
                }
                out.append(formattedLine.data(), cut);
                break;
            }
            out.append(formattedLine);
        }

        while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) {
            out.pop_back();
        }
        return out;
    }

    bool Updater::validateNroFile(const std::string& filePath, uint64_t expectedSize, std::string& outError) {
        outError.clear();
        Core::UniqueFile fp = Core::openFile(filePath.c_str(), "rb");
        if (!fp) {
            outError = "Não foi possível abrir o arquivo .nro temporário.";
            return false;
        }

        if (std::fseek(fp.get(), 0, SEEK_END) != 0) {
            outError = "Falha ao verificar tamanho do arquivo baixado.";
            return false;
        }
        long rawLen = std::ftell(fp.get());
        if (rawLen < 0) {
            outError = "Tamanho inválido no arquivo baixado.";
            return false;
        }
        uint64_t actualSize = static_cast<uint64_t>(rawLen);

        if (actualSize < kMinValidNroSizeBytes) {
            outError = "Arquivo baixado inválido ou incompleto (< 64 KB).";
            return false;
        }
        if (expectedSize > 0 && actualSize != expectedSize) {
            outError = "Tamanho do arquivo diverge do tamanho oficial do asset.";
            return false;
        }

        if (std::fseek(fp.get(), 0, SEEK_SET) != 0) {
            outError = "Falha ao posicionar leitura do cabeçalho NRO.";
            return false;
        }

        unsigned char hdr[32]{};
        if (std::fread(hdr, 1, sizeof(hdr), fp.get()) != sizeof(hdr)) {
            outError = "Falha ao ler cabeçalho binário do arquivo.";
            return false;
        }

        // Assinatura mágica NRO0 em 0x10..0x13
        if (hdr[0x10] != 'N' || hdr[0x11] != 'R' || hdr[0x12] != 'O' || hdr[0x13] != '0') {
            outError = "Assinatura binária inválida (esperado cabeçalho NRO0).";
            return false;
        }

        uint32_t nroSize = static_cast<uint32_t>(hdr[0x18]) |
                           (static_cast<uint32_t>(hdr[0x19]) << 8) |
                           (static_cast<uint32_t>(hdr[0x1A]) << 16) |
                           (static_cast<uint32_t>(hdr[0x1B]) << 24);

        if (nroSize < 0x80U || static_cast<uint64_t>(nroSize) > actualSize) {
            outError = "Campo nro_size inconsistente ou arquivo NRO truncado.";
            return false;
        }

        return true;
    }

    bool Updater::parseSha256ChecksumText(
        std::string_view content,
        std::string_view expectedAssetName,
        std::string& outSha256Hex
    ) {
        outSha256Hex.clear();
        if (content.empty() || content.size() > kMaxChecksumFileBytes) {
            return false;
        }

        auto basenameOf = [](std::string_view path) noexcept -> std::string_view {
            size_t slash = path.find_last_of("/\\");
            return (slash == std::string_view::npos) ? path : path.substr(slash + 1U);
        };

        const std::string_view expectedBase = basenameOf(expectedAssetName);
        std::string matchedHash;
        std::string bareHash;
        bool sawFilenameMismatch = false;

        size_t pos = 0;
        while (pos < content.size()) {
            size_t nl = content.find('\n', pos);
            std::string_view line = (nl == std::string_view::npos)
                ? content.substr(pos)
                : content.substr(pos, nl - pos);
            pos = (nl == std::string_view::npos) ? content.size() : (nl + 1U);

            line = trimSpaces(line);
            if (line.empty() || line.front() == '#') {
                continue;
            }

            size_t ws = 0;
            while (ws < line.size() && !std::isspace(static_cast<unsigned char>(line[ws]))) {
                ++ws;
            }
            std::string_view digestToken = line.substr(0, ws);
            if (!Storage::Sha256::isValidSha256Hex(digestToken)) {
                return false;
            }

            std::string normalizedDigest = Storage::Sha256::normalizeHexLower(digestToken);
            std::string_view rest = trimSpaces(line.substr(ws));
            if (!rest.empty() && rest.front() == '*') {
                rest.remove_prefix(1U);
                rest = trimSpaces(rest);
            }

            if (rest.empty()) {
                if (bareHash.empty()) {
                    bareHash = std::move(normalizedDigest);
                }
            } else {
                std::string_view entryBase = basenameOf(rest);
                if (expectedAssetName.empty() ||
                    equalsIgnoreCase(rest, expectedAssetName) ||
                    equalsIgnoreCase(entryBase, expectedBase)) {
                    matchedHash = std::move(normalizedDigest);
                } else {
                    sawFilenameMismatch = true;
                }
            }
        }

        if (!matchedHash.empty()) {
            outSha256Hex = std::move(matchedHash);
            return true;
        }
        if (sawFilenameMismatch) {
            return false;
        }
        if (!bareHash.empty()) {
            outSha256Hex = std::move(bareHash);
            return true;
        }
        return false;
    }

    bool Updater::computeFileSha256Streaming(
        const std::string& filePath,
        std::string& outSha256Hex,
        const std::atomic<bool>* cancelToken
    ) {
        outSha256Hex.clear();
        Core::UniqueFile fp = Core::openFile(filePath.c_str(), "rb");
        if (!fp) {
            return false;
        }

        constexpr size_t kChunkSize = 64U * 1024U;
        std::vector<unsigned char> buffer(kChunkSize);
        Storage::Sha256 sha;

        size_t bytesRead = 0;
        while ((bytesRead = std::fread(buffer.data(), 1, kChunkSize, fp.get())) > 0) {
            if (cancelToken && cancelToken->load(std::memory_order_relaxed)) {
                return false;
            }
            sha.update(buffer.data(), bytesRead);
        }
        if (std::ferror(fp.get())) {
            return false;
        }

        outSha256Hex = sha.finalizeHex();
        return (outSha256Hex.size() == 64U);
    }

    bool Updater::validateNroFileWithChecksum(
        const std::string& filePath,
        uint64_t expectedSize,
        std::string_view checksumAssetContent,
        std::string_view expectedAssetName,
        std::string& outError,
        const std::atomic<bool>* cancelToken
    ) {
        if (!validateNroFile(filePath, expectedSize, outError)) {
            return false;
        }

        if (checksumAssetContent.empty()) {
            outError = "Arquivo de checksum SHA-256 ausente na release; atualização bloqueada por segurança.";
            return false;
        }

        std::string expectedHash;
        if (!parseSha256ChecksumText(checksumAssetContent, expectedAssetName, expectedHash)) {
            outError = "Arquivo de checksum SHA-256 corrompido ou formato inválido.";
            return false;
        }

        std::string actualHash;
        if (!computeFileSha256Streaming(filePath, actualHash, cancelToken)) {
            outError = (cancelToken && cancelToken->load(std::memory_order_relaxed))
                ? "Validação cancelada pelo usuário."
                : "Falha ao calcular SHA-256 do pacote .nro baixado.";
            return false;
        }

        if (actualHash != expectedHash) {
            outError = "Falha de integridade criptográfica: checksum SHA-256 do binário .nro não confere.";
            return false;
        }

        outError.clear();
        return true;
    }

    bool Updater::atomicReplaceFile(const std::string& targetPath, const std::string& tmpPath, std::string& outError) {
        outError.clear();
        if (targetPath.empty() || tmpPath.empty()) {
            outError = "Caminho de origem ou destino inválido.";
            return false;
        }

        std::string bakPath = targetPath + ".bak";
        std::remove(bakPath.c_str());

        bool targetExisted = fileExists(targetPath.c_str());
        if (targetExisted) {
            if (std::rename(targetPath.c_str(), bakPath.c_str()) != 0) {
                outError = "Falha ao criar backup de segurança (.bak) do executável atual (erro " + std::to_string(errno) + ").";
                return false;
            }
        }

        if (std::rename(tmpPath.c_str(), targetPath.c_str()) != 0) {
            if (targetExisted) {
                std::rename(bakPath.c_str(), targetPath.c_str());
            }
            std::remove(tmpPath.c_str());
            outError = "Falha ao mover novo binário para o destino; versão anterior restaurada.";
            return false;
        }

        if (targetExisted) {
            std::remove(bakPath.c_str());
        }
        return true;
    }

    bool Updater::replaceRunningExecutable(
        const std::string& targetPath,
        const std::string& tmpPath,
        const std::function<void()>& releaseExecutable,
        const std::function<void()>& reopenExecutable,
        std::string& outError
    ) {
        releaseExecutable();
        const bool ok = atomicReplaceFile(targetPath, tmpPath, outError);
        reopenExecutable();
        return ok;
    }

    void Updater::cleanupOrphanArtifacts(const std::string& targetNroPath) {
        if (targetNroPath.empty()) return;
        std::string tmpPath = targetNroPath + ".tmp";
        std::string bakPath = targetNroPath + ".bak";
        std::remove(tmpPath.c_str());
        std::remove(bakPath.c_str());
    }

    std::string Updater::formatByteSize(uint64_t bytes) {
        if (bytes < 1024ULL) {
            return std::to_string(static_cast<unsigned long long>(bytes)) + " B";
        }
        if (bytes < 1024ULL * 1024ULL) {
            const uint64_t tenths = (bytes * 10ULL + 512ULL) / 1024ULL;
            return std::to_string(tenths / 10ULL) + "," + std::to_string(tenths % 10ULL) + " KB";
        }
        const uint64_t tenths = (bytes * 10ULL + 524288ULL) / (1024ULL * 1024ULL);
        return std::to_string(tenths / 10ULL) + "," + std::to_string(tenths % 10ULL) + " MB";
    }

} // namespace Network
