#include "title_resolver.hpp"
#include "log.hpp"
#include <array>
#include <cctype>
#include <cstdio>
#include <ctime>

namespace Utils {

    namespace {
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
        std::string cachePath
    ) : m_customTitlesPath(std::move(customTitlesPath)),
        m_cachePath(std::move(cachePath)) {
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

} // namespace Utils
