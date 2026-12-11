#pragma once
#include "../common.hpp"
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Utils {

    /**
     * Parser JSON incremental (streaming byte-a-byte) para titledb / custom_titles.
     * Suporta mapas planos {"TITLE_ID": "Nome"} e objetos aninhados estilo blawar/titledb
     * descartando metadados pesados (descrições, imagens, etc.) sem alocar o JSON inteiro.
     */
    class TitleDbStreamParser {
    public:
        static constexpr size_t kMaxCapturedStringBytes = 512U;

        explicit TitleDbStreamParser(std::unordered_map<std::string, std::string>& targetMap);

        void feed(std::string_view chunk);
        void finish();

        size_t addedCount() const noexcept { return m_addedCount; }
        bool hasError() const noexcept { return m_error; }

    private:
        enum class Depth1Expect { KEY_OR_END, COLON, VALUE, COMMA_OR_END };
        enum class Depth2Expect { KEY_OR_END, COLON, VALUE, COMMA_OR_END };

        void processStringChar(unsigned char c);
        void flushPendingSurrogate();
        void onStringCompleted();
        void finalizeDepth2Object();

        std::unordered_map<std::string, std::string>& m_out;
        std::vector<char> m_stack;
        Depth1Expect m_d1Expect = Depth1Expect::KEY_OR_END;
        Depth2Expect m_d2Expect = Depth2Expect::KEY_OR_END;

        bool m_started = false;
        bool m_finished = false;
        bool m_error = false;
        bool m_inString = false;
        bool m_captureString = false;
        int m_escapeState = 0; // 0=none, 1=backslash, 2..5=reading \uXXXX digits
        uint32_t m_unicodeAccum = 0;
        uint32_t m_pendingHighSurrogate = 0;

        std::string m_strBuf;
        std::string m_depth1Key;
        std::string m_depth2Key;
        std::string m_entryId;
        std::string m_entryName;
        size_t m_addedCount = 0U;
    };

    /**
     * Resolvedor local + remoto (titledb) de Title IDs do Nintendo Switch para nomes legíveis.
     * Prioridade: custom_titles.json > cache/base externa > fallback "Título Desconhecido [TITLE_ID]".
     */
    class TitleResolver {
    public:
        static constexpr const char* kDefaultTitleDbUrl =
            "https://raw.githubusercontent.com/blawar/titledb/master/US.en.json";

        using RemoteFetchFn = std::function<bool(std::string_view url, std::string& outBody)>;

        static TitleResolver& instance();

        explicit TitleResolver(
            std::string customTitlesPath = "sdmc:/config/gdrive-sync/custom_titles.json",
            std::string cachePath = "sdmc:/config/gdrive-sync/titledb_cache.json",
            std::string remoteUrl = kDefaultTitleDbUrl
        );
        ~TitleResolver() = default;

        bool loadCustomTitles(std::string_view filePath);
        bool loadCacheFile(std::string_view filePath);
        bool saveCacheAtomic(std::string_view filePath) const;

        bool refreshRemoteCacheIfStale(
            int maxAgeSeconds = 7 * 86400,
            RemoteFetchFn customFetcher = nullptr
        );

        std::string resolveName(u64 titleId) const;
        std::string resolveName(std::string_view titleIdHex) const;

        std::string formatTitleForLog(u64 titleId) const;
        std::string formatTitleForLog(std::string_view titleIdHex) const;

        size_t customCount() const;
        size_t cacheCount() const;

        static std::string normalizeTitleIdHex(u64 titleId);
        static std::string normalizeTitleIdHex(std::string_view rawId);
        static size_t parseTitleDbJson(
            std::string_view json,
            std::unordered_map<std::string, std::string>& outMap
        );

    private:
        void loadDefaultsIfEmpty();
        bool saveCacheAtomicLocked(const std::string& filePath) const;

        mutable std::mutex m_mutex;
        std::string m_customTitlesPath;
        std::string m_cachePath;
        std::string m_remoteUrl;
        std::unordered_map<std::string, std::string> m_customTitles;
        std::unordered_map<std::string, std::string> m_dbTitles;
    };

} // namespace Utils
