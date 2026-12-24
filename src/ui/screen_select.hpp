#pragma once
#include "renderer2d.hpp"
#include "texture_cache.hpp"
#include "../storage/save_manager.hpp"
#include "../network/drive_client.hpp"
#include <array>
#include <vector>

namespace UI {

    enum class SelectTouchAction {
        NONE,
        SYNC_SELECTED,
        OPEN_HISTORY,
        BACK
    };

    class ScreenSelect {
    public:
        ScreenSelect(
            Display& display,
            TextureCache& textures,
            Storage::SaveManager& saveManager,
            Network::DriveClient& client
        );

        void refreshGames();
        void resetFocusAnimation() noexcept { m_focusLerp.reset(); }
        void triggerPressFlash() noexcept { m_pressFlash.trigger(m_selectedIndex); }
        void handleInput(u64 kDown);
        SelectTouchAction handleTouch(const TouchEvent& touch);
        void renderStatic();
        void renderDynamic();
        void render();

        uint64_t getStaticStateKey() const noexcept;
        u64 getSelectedTitleId() const noexcept { return getSelectedKey().titleId; }
        Storage::SaveKey getSelectedKey() const noexcept; // titleId 0 = nenhum

    private:
        Display& m_display;
        TextureCache& m_textures;
        Storage::SaveManager& m_saveManager;
        Network::DriveClient& m_client;

        std::vector<Storage::GameSaveInfo> m_games;
        int m_selectedIndex;
        int m_scrollOffset;
        u64 m_dataRevision = 1;

        FocusLerp m_focusLerp;
        PressFlash m_pressFlash;

        std::array<FooterHitBox, 4> m_footerHits{};
        size_t m_footerHitCount;
    };

} // namespace UI
