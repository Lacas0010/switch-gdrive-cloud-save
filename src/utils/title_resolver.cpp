#include "title_resolver.hpp"
#include "log.hpp"
#if defined(HAS_LIBCURL_HEADER) && !defined(TITLE_RESOLVER_NO_CURL)
#include "../network/curl_session.hpp"
#endif
#include <array>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <sys/stat.h>

#if defined(_WIN32)
#include <direct.h>
#define MKDIR_TR(p) _mkdir(p)
#else
#define MKDIR_TR(p) mkdir(p, 0777)
#endif

namespace Utils {

    namespace {
        void ensureParentDirs(const std::string& filePath) {
            for (size_t i = 0; i < filePath.size(); ++i) {
                if (filePath[i] == '/' || filePath[i] == '\\') {
                    if (i > 0 && filePath[i - 1] != ':') {
                        std::string sub = filePath.substr(0, i);
                        MKDIR_TR(sub.c_str());
                    }
                }
            }
        }

        void appendUtf8Codepoint(uint32_t cp, std::string& out, size_t maxBytes) {
            char tmp[4];
            size_t len = 0;
            if (cp <= 0x7FU) {
                tmp[0] = static_cast<char>(cp);
                len = 1U;
            } else if (cp <= 0x7FFU) {
                tmp[0] = static_cast<char>(0xC0U | ((cp >> 6) & 0x1FU));
                tmp[1] = static_cast<char>(0x80U | (cp & 0x3FU));
                len = 2U;
            } else if (cp <= 0xFFFFU) {
                tmp[0] = static_cast<char>(0xE0U | ((cp >> 12) & 0x0FU));
                tmp[1] = static_cast<char>(0x80U | ((cp >> 6) & 0x3FU));
                tmp[2] = static_cast<char>(0x80U | (cp & 0x3FU));
                len = 3U;
            } else if (cp <= 0x10FFFFU) {
                tmp[0] = static_cast<char>(0xF0U | ((cp >> 18) & 0x07U));
                tmp[1] = static_cast<char>(0x80U | ((cp >> 12) & 0x3FU));
                tmp[2] = static_cast<char>(0x80U | ((cp >> 6) & 0x3FU));
                tmp[3] = static_cast<char>(0x80U | (cp & 0x3FU));
                len = 4U;
            }
            if (len > 0 && out.size() + len <= maxBytes) {
                out.append(tmp, len);
            }
        }

        int hexDigitValue(unsigned char c) noexcept {
            if (c >= '0' && c <= '9') return static_cast<int>(c - '0');
            if (c >= 'a' && c <= 'f') return static_cast<int>(c - 'a' + 10);
            if (c >= 'A' && c <= 'F') return static_cast<int>(c - 'A' + 10);
            return -1;
        }

        std::string jsonEscape(std::string_view s) {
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

        bool parseTitleDbFileStreaming(
            const std::string& filePath,
            std::unordered_map<std::string, std::string>& outMap
        ) {
            auto fp = Core::openFile(filePath.c_str(), "rb");
            if (!fp) return false;

            constexpr size_t kChunkSize = 32U * 1024U;
            std::vector<char> chunkBuf(kChunkSize);
            TitleDbStreamParser parser(outMap);

            size_t n = 0;
            while ((n = std::fread(chunkBuf.data(), 1, kChunkSize, fp.get())) > 0) {
                parser.feed(std::string_view(chunkBuf.data(), n));
            }
            if (std::ferror(fp.get())) {
                return false;
            }
            parser.finish();
            return parser.addedCount() > 0U;
        }

#if defined(HAS_LIBCURL_HEADER) && !defined(TITLE_RESOLVER_NO_CURL)
        struct CurlStreamParserCtx {
            TitleDbStreamParser* parser = nullptr;
            size_t bytesReceived = 0;
            static constexpr size_t kMaxStreamBytes = 64U * 1024U * 1024U;
        };

        static size_t curlWriteTitleDbStreamCallback(void* contents, size_t size, size_t nmemb, void* userp) {
            const size_t total = size * nmemb;
            auto* ctx = static_cast<CurlStreamParserCtx*>(userp);
            if (!ctx || !ctx->parser) return 0;
            if (ctx->bytesReceived + total > CurlStreamParserCtx::kMaxStreamBytes) {
                return 0;
            }
            ctx->bytesReceived += total;
            if (total > 0 && contents) {
                ctx->parser->feed(std::string_view(static_cast<const char*>(contents), total));
            }
            return total;
        }

        bool fetchWithCurlStreaming(
            std::string_view url,
            std::unordered_map<std::string, std::string>& outMap
        ) {
            Core::UniqueCurl curl(curl_easy_init());
            if (!curl) return false;

            if (!Network::applyReusableCurlDefaults(curl.get())) {
                return false;
            }

            std::unordered_map<std::string, std::string> streamedMap;
            TitleDbStreamParser parser(streamedMap);
            CurlStreamParserCtx ctx;
            ctx.parser = &parser;

            std::string urlStr(url);
            curl_easy_setopt(curl.get(), CURLOPT_URL, urlStr.c_str());
            curl_easy_setopt(curl.get(), CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(curl.get(), CURLOPT_MAXREDIRS, 5L);
            curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, 5L);
            curl_easy_setopt(curl.get(), CURLOPT_LOW_SPEED_LIMIT, 1024L);
            curl_easy_setopt(curl.get(), CURLOPT_LOW_SPEED_TIME, 10L);
            curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, 20L);
            curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, "gdrive-sync/" APP_VERSION_STR);
            curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, curlWriteTitleDbStreamCallback);
            curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &ctx);

            CURLcode rc = curl_easy_perform(curl.get());
            long httpCode = 0;
            curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &httpCode);
            if (rc != CURLE_OK || ctx.bytesReceived == 0U || (httpCode != 0 && (httpCode < 200 || httpCode >= 300))) {
                return false;
            }

            parser.finish();
            if (parser.addedCount() == 0U) {
                return false;
            }
            for (auto& [k, v] : streamedMap) {
                outMap[k] = std::move(v);
            }
            return true;
        }
#endif
    } // namespace

    TitleDbStreamParser::TitleDbStreamParser(std::unordered_map<std::string, std::string>& targetMap)
        : m_out(targetMap) {
        m_stack.reserve(16U);
    }

    void TitleDbStreamParser::flushPendingSurrogate() {
        if (m_pendingHighSurrogate != 0U) {
            if (m_captureString) {
                appendUtf8Codepoint(m_pendingHighSurrogate, m_strBuf, kMaxCapturedStringBytes);
            }
            m_pendingHighSurrogate = 0U;
        }
    }

    void TitleDbStreamParser::processStringChar(unsigned char c) {
        if (m_escapeState == 0) {
            if (c == '\\') {
                m_escapeState = 1;
                return;
            }
            if (c == '"') {
                flushPendingSurrogate();
                m_inString = false;
                onStringCompleted();
                return;
            }
            flushPendingSurrogate();
            if (m_captureString && m_strBuf.size() < kMaxCapturedStringBytes) {
                m_strBuf.push_back(static_cast<char>(c));
            }
            return;
        }

        if (m_escapeState == 1) {
            if (c == 'u') {
                m_escapeState = 2;
                m_unicodeAccum = 0U;
                return;
            }
            flushPendingSurrogate();
            char decoded = static_cast<char>(c);
            switch (c) {
                case '"':  decoded = '"';  break;
                case '\\': decoded = '\\'; break;
                case '/':  decoded = '/';  break;
                case 'b':  decoded = '\b'; break;
                case 'f':  decoded = '\f'; break;
                case 'n':  decoded = '\n'; break;
                case 'r':  decoded = '\r'; break;
                case 't':  decoded = '\t'; break;
                default: break;
            }
            if (m_captureString && m_strBuf.size() < kMaxCapturedStringBytes) {
                m_strBuf.push_back(decoded);
            }
            m_escapeState = 0;
            return;
        }

        // Reading 4 hex digits for \uXXXX (states 2..5)
        int hv = hexDigitValue(c);
        if (hv < 0) {
            flushPendingSurrogate();
            m_escapeState = 0;
            if (c == '"') {
                m_inString = false;
                onStringCompleted();
            }
            return;
        }

        m_unicodeAccum = (m_unicodeAccum << 4U) | static_cast<uint32_t>(hv);
        if (m_escapeState < 5) {
            ++m_escapeState;
            return;
        }

        m_escapeState = 0;
        if (m_pendingHighSurrogate != 0U) {
            if (m_unicodeAccum >= 0xDC00U && m_unicodeAccum <= 0xDFFFU) {
                uint32_t cp = 0x10000U + (((m_pendingHighSurrogate - 0xD800U) << 10U) | (m_unicodeAccum - 0xDC00U));
                m_pendingHighSurrogate = 0U;
                if (m_captureString) {
                    appendUtf8Codepoint(cp, m_strBuf, kMaxCapturedStringBytes);
                }
                return;
            }
            flushPendingSurrogate();
        }

        if (m_unicodeAccum >= 0xD800U && m_unicodeAccum <= 0xDBFFU) {
            m_pendingHighSurrogate = m_unicodeAccum;
        } else if (m_captureString) {
            appendUtf8Codepoint(m_unicodeAccum, m_strBuf, kMaxCapturedStringBytes);
        }
    }

    void TitleDbStreamParser::onStringCompleted() {
        if (m_stack.size() == 1U && m_stack[0] == '{') {
            if (m_d1Expect == Depth1Expect::KEY_OR_END) {
                m_depth1Key = std::move(m_strBuf);
                m_d1Expect = Depth1Expect::COLON;
            } else if (m_d1Expect == Depth1Expect::VALUE) {
                if (!m_depth1Key.empty() && m_depth1Key[0] != '_' && !m_strBuf.empty()) {
                    std::string normId = TitleResolver::normalizeTitleIdHex(m_depth1Key);
                    if (!normId.empty()) {
                        m_out[normId] = std::move(m_strBuf);
                        ++m_addedCount;
                    }
                }
                m_d1Expect = Depth1Expect::COMMA_OR_END;
            }
        } else if (m_stack.size() == 2U && m_stack[1] == '{') {
            if (m_d2Expect == Depth2Expect::KEY_OR_END) {
                m_depth2Key = std::move(m_strBuf);
                m_d2Expect = Depth2Expect::COLON;
            } else if (m_d2Expect == Depth2Expect::VALUE) {
                if (m_depth2Key == "id" && !m_strBuf.empty()) {
                    m_entryId = std::move(m_strBuf);
                } else if (m_depth2Key == "name" && !m_strBuf.empty()) {
                    m_entryName = std::move(m_strBuf);
                }
                m_d2Expect = Depth2Expect::COMMA_OR_END;
            }
        }
        m_strBuf.clear();
        m_captureString = false;
    }

    void TitleDbStreamParser::finalizeDepth2Object() {
        if (!m_depth1Key.empty() && m_depth1Key[0] != '_' && !m_entryName.empty()) {
            std::string normId = !m_entryId.empty()
                ? TitleResolver::normalizeTitleIdHex(m_entryId)
                : TitleResolver::normalizeTitleIdHex(m_depth1Key);
            if (!normId.empty()) {
                m_out[normId] = std::move(m_entryName);
                ++m_addedCount;
            }
        }
        m_entryId.clear();
        m_entryName.clear();
        m_depth2Key.clear();
    }

    void TitleDbStreamParser::feed(std::string_view chunk) {
        if (m_error || m_finished) return;

        for (char rawC : chunk) {
            unsigned char c = static_cast<unsigned char>(rawC);
            if (m_inString) {
                processStringChar(c);
                continue;
            }

            if (!m_started) {
                if (c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == 0xEFU || c == 0xBBU || c == 0xBFU) {
                    continue;
                }
                if (c == '{') {
                    m_started = true;
                    m_stack.push_back('{');
                    m_d1Expect = Depth1Expect::KEY_OR_END;
                    continue;
                }
                m_error = true;
                return;
            }

            if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                continue;
            }

            const size_t depth = m_stack.size();
            if (depth == 1U) {
                if (m_d1Expect == Depth1Expect::KEY_OR_END) {
                    if (c == '"') {
                        m_inString = true;
                        m_captureString = true;
                        m_strBuf.clear();
                    } else if (c == '}') {
                        m_stack.pop_back();
                        m_finished = true;
                        return;
                    } else if (c == ',') {
                        continue;
                    } else {
                        m_error = true;
                        return;
                    }
                } else if (m_d1Expect == Depth1Expect::COLON) {
                    if (c == ':') {
                        m_d1Expect = Depth1Expect::VALUE;
                    } else {
                        m_error = true;
                        return;
                    }
                } else if (m_d1Expect == Depth1Expect::VALUE) {
                    if (c == '"') {
                        m_inString = true;
                        m_captureString = (!m_depth1Key.empty() && m_depth1Key[0] != '_');
                        m_strBuf.clear();
                    } else if (c == '{') {
                        m_stack.push_back('{');
                        m_entryId.clear();
                        m_entryName.clear();
                        m_depth2Key.clear();
                        m_d2Expect = Depth2Expect::KEY_OR_END;
                    } else if (c == '[') {
                        m_stack.push_back('[');
                    } else if (c == ',') {
                        m_d1Expect = Depth1Expect::KEY_OR_END;
                    } else if (c == '}') {
                        m_stack.pop_back();
                        m_finished = true;
                        return;
                    }
                } else { // COMMA_OR_END
                    if (c == ',') {
                        m_d1Expect = Depth1Expect::KEY_OR_END;
                    } else if (c == '}') {
                        m_stack.pop_back();
                        m_finished = true;
                        return;
                    }
                }
            } else if (depth == 2U && m_stack[1] == '{') {
                if (m_d2Expect == Depth2Expect::KEY_OR_END) {
                    if (c == '"') {
                        m_inString = true;
                        m_captureString = true;
                        m_strBuf.clear();
                    } else if (c == '}') {
                        finalizeDepth2Object();
                        m_stack.pop_back();
                        m_d1Expect = Depth1Expect::COMMA_OR_END;
                    } else if (c == ',') {
                        continue;
                    } else {
                        m_error = true;
                        return;
                    }
                } else if (m_d2Expect == Depth2Expect::COLON) {
                    if (c == ':') {
                        m_d2Expect = Depth2Expect::VALUE;
                    } else {
                        m_error = true;
                        return;
                    }
                } else if (m_d2Expect == Depth2Expect::VALUE) {
                    if (c == '"') {
                        m_inString = true;
                        m_captureString = ((m_depth2Key == "id" || m_depth2Key == "name") &&
                                           (m_depth1Key.empty() || m_depth1Key[0] != '_'));
                        m_strBuf.clear();
                    } else if (c == '{' || c == '[') {
                        if (m_stack.size() >= 64U) {
                            m_error = true;
                            return;
                        }
                        m_stack.push_back(static_cast<char>(c));
                    } else if (c == ',') {
                        m_d2Expect = Depth2Expect::KEY_OR_END;
                    } else if (c == '}') {
                        finalizeDepth2Object();
                        m_stack.pop_back();
                        m_d1Expect = Depth1Expect::COMMA_OR_END;
                    }
                } else { // D2 COMMA_OR_END
                    if (c == ',') {
                        m_d2Expect = Depth2Expect::KEY_OR_END;
                    } else if (c == '}') {
                        finalizeDepth2Object();
                        m_stack.pop_back();
                        m_d1Expect = Depth1Expect::COMMA_OR_END;
                    }
                }
            } else {
                // Ignora strings e subestruturas dentro de arrays de depth 2 ou objetos/arrays depth >= 3
                if (c == '"') {
                    m_inString = true;
                    m_captureString = false;
                    m_strBuf.clear();
                } else if (c == '{' || c == '[') {
                    if (m_stack.size() >= 64U) {
                        m_error = true;
                        return;
                    }
                    m_stack.push_back(static_cast<char>(c));
                } else if (c == '}' || c == ']') {
                    char expectedOpen = (c == '}') ? '{' : '[';
                    if (m_stack.empty() || m_stack.back() != expectedOpen) {
                        m_error = true;
                        return;
                    }
                    m_stack.pop_back();
                    if (m_stack.size() == 1U) {
                        m_d1Expect = Depth1Expect::COMMA_OR_END;
                    } else if (m_stack.size() == 2U && m_stack[1] == '{') {
                        m_d2Expect = Depth2Expect::COMMA_OR_END;
                    }
                }
            }
        }
    }

    void TitleDbStreamParser::finish() {
        if (m_inString || !m_stack.empty()) {
            // Se stream terminou antes de fechar objeto root, preserva entradas já fechadas de forma segura
            m_inString = false;
        }
        m_finished = true;
    }

    TitleResolver& TitleResolver::instance() {
        static TitleResolver s_instance;
        return s_instance;
    }

    TitleResolver::TitleResolver(
        std::string customTitlesPath,
        std::string cachePath,
        std::string remoteUrl
    ) : m_customTitlesPath(std::move(customTitlesPath)),
        m_cachePath(std::move(cachePath)),
        m_remoteUrl(std::move(remoteUrl)) {
        loadDefaultsIfEmpty();
    }

    void TitleResolver::loadDefaultsIfEmpty() {
        if (!m_customTitlesPath.empty()) {
            if (!loadCustomTitles(m_customTitlesPath)) {
                loadCustomTitles("custom_titles.json");
            }
        }
        if (!m_cachePath.empty()) {
            if (!loadCacheFile(m_cachePath)) {
                loadCacheFile("data/titledb_cache.json");
            }
        }
    }

    std::string TitleResolver::normalizeTitleIdHex(u64 titleId) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%016llX", static_cast<unsigned long long>(titleId));
        return std::string(buf);
    }

    std::string TitleResolver::normalizeTitleIdHex(std::string_view rawId) {
        while (!rawId.empty() && (rawId.front() == ' ' || rawId.front() == '\t')) {
            rawId.remove_prefix(1U);
        }
        while (!rawId.empty() && (rawId.back() == ' ' || rawId.back() == '\t')) {
            rawId.remove_suffix(1U);
        }
        if (rawId.size() >= 2U && rawId[0] == '0' && (rawId[1] == 'x' || rawId[1] == 'X')) {
            rawId.remove_prefix(2U);
        }
        if (rawId.empty() || rawId.size() > 16U) return "";

        std::string norm;
        norm.reserve(16U);
        for (size_t i = rawId.size(); i < 16U; ++i) {
            norm.push_back('0');
        }
        for (char c : rawId) {
            if (c >= '0' && c <= '9') {
                norm.push_back(c);
            } else if (c >= 'a' && c <= 'f') {
                norm.push_back(static_cast<char>(c - 'a' + 'A'));
            } else if (c >= 'A' && c <= 'F') {
                norm.push_back(c);
            } else {
                return "";
            }
        }
        return norm;
    }

    size_t TitleResolver::parseTitleDbJson(
        std::string_view json,
        std::unordered_map<std::string, std::string>& outMap
    ) {
        TitleDbStreamParser parser(outMap);
        parser.feed(json);
        parser.finish();
        return parser.addedCount();
    }

    bool TitleResolver::loadCustomTitles(std::string_view filePath) {
        std::unordered_map<std::string, std::string> parsed;
        if (!parseTitleDbFileStreaming(std::string(filePath), parsed)) return false;

        std::lock_guard<std::mutex> lock(m_mutex);
        for (auto& [k, v] : parsed) {
            m_customTitles[k] = std::move(v);
        }
        return true;
    }

    bool TitleResolver::loadCacheFile(std::string_view filePath) {
        std::unordered_map<std::string, std::string> parsed;
        if (!parseTitleDbFileStreaming(std::string(filePath), parsed)) return false;

        std::lock_guard<std::mutex> lock(m_mutex);
        for (auto& [k, v] : parsed) {
            m_dbTitles[k] = std::move(v);
        }
        return true;
    }

    bool TitleResolver::saveCacheAtomic(std::string_view filePath) const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return saveCacheAtomicLocked(std::string(filePath));
    }

    bool TitleResolver::saveCacheAtomicLocked(const std::string& filePath) const {
        if (filePath.empty()) return false;
        ensureParentDirs(filePath);
        std::string tmpPath = filePath + ".tmp";
        std::string bakPath = filePath + ".bak";
        std::remove(tmpPath.c_str());

        bool renamed = false;
        auto tmpGuard = Core::makeScopeGuard([&]() {
            if (!renamed) {
                std::remove(tmpPath.c_str());
            }
        });

        {
            auto fp = Core::openFile(tmpPath.c_str(), "wb");
            if (!fp) return false;

            std::fprintf(fp.get(), "{\n");
            size_t idx = 0;
            for (const auto& [tid, title] : m_dbTitles) {
                std::fprintf(
                    fp.get(),
                    "  \"%s\": \"%s\"%s\n",
                    jsonEscape(tid).c_str(),
                    jsonEscape(title).c_str(),
                    (idx + 1U < m_dbTitles.size()) ? "," : ""
                );
                ++idx;
            }
            std::fprintf(fp.get(), "}\n");
            if (std::fflush(fp.get()) != 0 || std::ferror(fp.get())) {
                return false;
            }
        }

        std::remove(bakPath.c_str());
        bool movedOrig = (std::rename(filePath.c_str(), bakPath.c_str()) == 0);
        if (std::rename(tmpPath.c_str(), filePath.c_str()) != 0) {
            if (movedOrig) {
                std::rename(bakPath.c_str(), filePath.c_str());
            }
            return false;
        }
        renamed = true;
        std::remove(bakPath.c_str());
        return true;
    }

    bool TitleResolver::refreshRemoteCacheIfStale(int maxAgeSeconds, RemoteFetchFn customFetcher) {
        std::string cachePath;
        std::string remoteUrl;
        bool hasCachedData = false;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            cachePath = m_cachePath;
            remoteUrl = m_remoteUrl;
            hasCachedData = !m_dbTitles.empty();
        }

        if (!cachePath.empty() && hasCachedData && maxAgeSeconds > 0) {
            struct stat st{};
            if (stat(cachePath.c_str(), &st) == 0 && st.st_size > 0) {
                std::time_t now = std::time(nullptr);
                if (now >= st.st_mtime && (now - st.st_mtime) < static_cast<std::time_t>(maxAgeSeconds)) {
                    return true;
                }
            }
        }

        if (remoteUrl.empty()) {
            return hasCachedData;
        }

        std::unordered_map<std::string, std::string> parsed;
        if (customFetcher) {
            std::string body;
            if (!customFetcher(remoteUrl, body) || body.empty()) {
                return hasCachedData;
            }
            if (parseTitleDbJson(body, parsed) == 0U) {
                return hasCachedData;
            }
        } else {
#if defined(HAS_LIBCURL_HEADER) && !defined(TITLE_RESOLVER_NO_CURL)
            if (!fetchWithCurlStreaming(remoteUrl, parsed) || parsed.empty()) {
                return hasCachedData;
            }
#else
            return hasCachedData;
#endif
        }

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            for (auto& [k, v] : parsed) {
                m_dbTitles[k] = std::move(v);
            }
            if (!m_cachePath.empty()) {
                saveCacheAtomicLocked(m_cachePath);
            }
        }
        return true;
    }

    std::string TitleResolver::resolveName(u64 titleId) const {
        return resolveName(normalizeTitleIdHex(titleId));
    }

    std::string TitleResolver::resolveName(std::string_view titleIdHex) const {
        std::string normId = normalizeTitleIdHex(titleIdHex);
        if (normId.empty()) {
            return "Título Desconhecido";
        }
        std::lock_guard<std::mutex> lock(m_mutex);
        auto itCustom = m_customTitles.find(normId);
        if (itCustom != m_customTitles.end() && !itCustom->second.empty()) {
            return itCustom->second;
        }
        auto itDb = m_dbTitles.find(normId);
        if (itDb != m_dbTitles.end() && !itDb->second.empty()) {
            return itDb->second;
        }
        return "Título Desconhecido";
    }

    std::string TitleResolver::formatTitleForLog(u64 titleId) const {
        std::string normId = normalizeTitleIdHex(titleId);
        return resolveName(normId) + " [" + normId + "]";
    }

    std::string TitleResolver::formatTitleForLog(std::string_view titleIdHex) const {
        std::string normId = normalizeTitleIdHex(titleIdHex);
        if (normId.empty()) {
            normId = std::string(titleIdHex);
        }
        return resolveName(normId) + " [" + normId + "]";
    }

    size_t TitleResolver::customCount() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_customTitles.size();
    }

    size_t TitleResolver::cacheCount() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_dbTitles.size();
    }

} // namespace Utils
