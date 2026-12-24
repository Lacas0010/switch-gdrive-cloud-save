#pragma once
#include "../common.hpp"
#include "../utils/lru_cache.hpp"
#include <string>
#include <memory>
#include <vector>

namespace UI {

    struct IconTexture {
        int width = 0;
        int height = 0;
        std::vector<u32> pixels; // Buffer RGBA8888
        bool valid = false;
    };

    struct GameMetadata {
        u64 titleId = 0;
        std::string name;
        std::string author;
        std::string version;
        IconTexture icon;
    };

    class TextureCache {
    public:
        TextureCache();
        ~TextureCache();

        void init();
        void cleanup();

        // Cada ícone ocupa 256 KB: só os últimos jogos vistos ficam na memória (até 8 MB)
        static constexpr size_t kMaxCachedGames = 32;

        const GameMetadata& getGameMetadata(u64 titleId);
        std::string getTitleName(u64 titleId);

    private:
        bool loadControlData(u64 titleId, GameMetadata& outMeta);

        bool m_initialized;
        Utils::LruCache<u64, GameMetadata, kMaxCachedGames> m_cache;
        GameMetadata m_defaultMeta;
    };

} // namespace UI
