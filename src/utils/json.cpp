#include "json.hpp"
#include <cstdint>
#include <cstdio>

namespace Utils::Json {

    namespace {
        constexpr int kMaxDepth = 64;

        void skipSpace(std::string_view s, size_t& p) noexcept {
            while (p < s.size() && (s[p] == ' ' || s[p] == '\t' || s[p] == '\r' || s[p] == '\n')) ++p;
        }

        // p aponta para a aspa inicial; termina logo após a aspa final
        bool skipString(std::string_view s, size_t& p) noexcept {
            if (p >= s.size() || s[p] != '"') return false;
            for (++p; p < s.size(); ++p) {
                if (s[p] == '\\') {
                    ++p;
                } else if (s[p] == '"') {
                    ++p;
                    return true;
                }
            }
            return false;
        }

        bool skipValue(std::string_view s, size_t& p) noexcept {
            skipSpace(s, p);
            if (p >= s.size()) return false;
            if (s[p] == '"') return skipString(s, p);

            if (s[p] == '{' || s[p] == '[') {
                char stack[kMaxDepth];
                int depth = 0;
                while (p < s.size()) {
                    const char c = s[p];
                    if (c == '"') {
                        if (!skipString(s, p)) return false;
                        continue;
                    }
                    ++p;
                    if (c == '{' || c == '[') {
                        if (depth == kMaxDepth) return false;
                        stack[depth++] = c;
                    } else if (c == '}' || c == ']') {
                        if (stack[depth - 1] != (c == '}' ? '{' : '[')) return false;
                        if (--depth == 0) return true;
                    }
                }
                return false;
            }

            const size_t start = p;
            while (p < s.size() && s[p] != ',' && s[p] != '}' && s[p] != ']' &&
                   s[p] != ' ' && s[p] != '\t' && s[p] != '\r' && s[p] != '\n') ++p;
            return p > start;
        }

        // fn retorna false para parar. Retorno: objeto bem formado até onde foi lido
        template <typename Fn>
        bool walkObject(std::string_view s, Fn&& fn) {
            size_t p = 0;
            skipSpace(s, p);
            if (p >= s.size() || s[p] != '{') return false;
            ++p;
            skipSpace(s, p);
            if (p < s.size() && s[p] == '}') return true;
            while (p < s.size()) {
                skipSpace(s, p);
                const size_t keyStart = p;
                if (!skipString(s, p)) return false;
                const std::string_view rawKey = s.substr(keyStart, p - keyStart);
                skipSpace(s, p);
                if (p >= s.size() || s[p] != ':') return false;
                ++p;
                skipSpace(s, p);
                const size_t valueStart = p;
                if (!skipValue(s, p)) return false;
                if (!fn(rawKey, s.substr(valueStart, p - valueStart))) return true;
                skipSpace(s, p);
                if (p < s.size() && s[p] == ',') {
                    ++p;
                    continue;
                }
                return p < s.size() && s[p] == '}';
            }
            return false;
        }

        bool hex4(std::string_view s, size_t p, uint32_t& out) noexcept {
            if (p + 4U > s.size()) return false;
            out = 0;
            for (size_t i = p; i < p + 4U; ++i) {
                const char c = s[i];
                out <<= 4U;
                if (c >= '0' && c <= '9') out |= static_cast<uint32_t>(c - '0');
                else if (c >= 'a' && c <= 'f') out |= static_cast<uint32_t>(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') out |= static_cast<uint32_t>(c - 'A' + 10);
                else return false;
            }
            return true;
        }

        void appendUtf8(uint32_t cp, std::string& out) {
            if (cp < 0x80U) {
                out.push_back(static_cast<char>(cp));
            } else if (cp < 0x800U) {
                out.push_back(static_cast<char>(0xC0U | (cp >> 6U)));
                out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
            } else if (cp < 0x10000U) {
                out.push_back(static_cast<char>(0xE0U | (cp >> 12U)));
                out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
                out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
            } else {
                out.push_back(static_cast<char>(0xF0U | (cp >> 18U)));
                out.push_back(static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU)));
                out.push_back(static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU)));
                out.push_back(static_cast<char>(0x80U | (cp & 0x3FU)));
            }
        }
    } // namespace

    std::string text(std::string_view raw) {
        if (raw.empty() || raw == "null") return "";
        if (raw.front() != '"' || raw.size() < 2U) return std::string(raw);

        const std::string_view s = raw.substr(1U, raw.size() - 2U);
        std::string out;
        out.reserve(s.size());
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] != '\\' || i + 1U >= s.size()) {
                out.push_back(s[i]);
                continue;
            }
            const char e = s[++i];
            switch (e) {
                case 'n': out.push_back('\n'); break;
                case 't': out.push_back('\t'); break;
                case 'r': out.push_back('\r'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'u': {
                    uint32_t cp = 0;
                    if (!hex4(s, i + 1U, cp)) break;
                    i += 4U;
                    uint32_t low = 0;
                    if (cp >= 0xD800U && cp <= 0xDBFFU && i + 2U < s.size() &&
                        s[i + 1U] == '\\' && s[i + 2U] == 'u' && hex4(s, i + 3U, low) &&
                        low >= 0xDC00U && low <= 0xDFFFU) {
                        cp = 0x10000U + ((cp - 0xD800U) << 10U) + (low - 0xDC00U);
                        i += 6U;
                    } else if (cp >= 0xD800U && cp <= 0xDFFFU) {
                        cp = 0xFFFDU;
                    }
                    appendUtf8(cp, out);
                    break;
                }
                default: out.push_back(e); break;
            }
        }
        return out;
    }

    std::string_view member(std::string_view object, std::string_view key) {
        std::string_view found;
        walkObject(object, [&](std::string_view rawKey, std::string_view rawValue) {
            const std::string_view plain = rawKey.substr(1U, rawKey.size() - 2U);
            const bool match = plain.find('\\') == std::string_view::npos ? plain == key : text(rawKey) == key;
            if (match) found = rawValue;
            return !match;
        });
        return found;
    }

    std::string memberText(std::string_view object, std::string_view key) {
        return text(member(object, key));
    }

    bool forEachElement(std::string_view s, const std::function<void(std::string_view)>& fn) {
        size_t p = 0;
        skipSpace(s, p);
        if (p >= s.size() || s[p] != '[') return false;
        ++p;
        skipSpace(s, p);
        if (p < s.size() && s[p] == ']') return true;
        while (p < s.size()) {
            skipSpace(s, p);
            const size_t start = p;
            if (!skipValue(s, p)) return false;
            fn(s.substr(start, p - start));
            skipSpace(s, p);
            if (p < s.size() && s[p] == ',') {
                ++p;
                continue;
            }
            return p < s.size() && s[p] == ']';
        }
        return false;
    }

    bool members(std::string_view object, std::vector<std::pair<std::string, std::string>>& out) {
        out.clear();
        return walkObject(object, [&](std::string_view rawKey, std::string_view rawValue) {
            out.emplace_back(text(rawKey), std::string(rawValue));
            return true;
        });
    }

    std::string quote(std::string_view value) {
        std::string out;
        out.reserve(value.size() + 2U);
        out.push_back('"');
        for (char c : value) {
            const auto u = static_cast<unsigned char>(c);
            if (c == '"' || c == '\\') {
                out.push_back('\\');
                out.push_back(c);
            } else if (u < 0x20U) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04X", static_cast<unsigned int>(u));
                out.append(buf);
            } else {
                out.push_back(c);
            }
        }
        out.push_back('"');
        return out;
    }

} // namespace Utils::Json
