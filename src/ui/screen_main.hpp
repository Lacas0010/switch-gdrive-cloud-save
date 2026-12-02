#pragma once
#include "renderer2d.hpp"
#include "texture_cache.hpp"
#include "../core/sync_engine.hpp"
#include "../network/drive_client.hpp"
#include "../storage/save_manager.hpp"
#include <array>
#include <string>
#include <vector>

namespace UI {

    enum class MainTouchAction {
        NONE,
        ACTIVATE_CARD,
        OPEN_HELP,
        OPEN_SETTINGS,
        OPEN_OAUTH,
        EXIT_APP
    };

    class ScreenMain {
    public:
        ScreenMain(
            Display& display,
            TextureCache& textures,
            Core::SyncEngine& engine,
            Network::DriveClient& client,
            Storage::SaveManager& saveManager
        );

        void refreshSummary();
        void resetFocusAnimation() noexcept { m_focusLerp.reset(); }
        void triggerPressFlash() noexcept { m_pressFlash.trigger(m_selectedCard); }
        void handleInput(u64 kDown);
        MainTouchAction handleTouch(const TouchEvent& touch);
        void renderStatic();
        void renderDynamic();
        void render();

        uint64_t getStaticStateKey() const noexcept;
        int getSelectedIndex() const noexcept { return m_selectedCard; }

    private:
        struct BentoLayout {
            Rect linkBanner{};
            Rect backupCard{};
            Rect restoreCard{};
            Rect manageCard{};
            bool hasLinkBanner = false;
        };

        void ensureFocusConsistent();
        BentoLayout computeBentoLayout(bool configured) const noexcept;
        void renderHeader(bool drawDynamicDot);
        void renderLeftStatus();
        void renderRightBentoStatic();
        void renderActionCard(const Rect& bounds, int cardId, const char* title, const char* line1, const char* line2, bool dimmed, bool focused);
        void renderShowcaseCard(const Rect& bounds, bool configured, bool focused);
        void renderFooter();

        Display& m_display;
        TextureCache& m_textures;
        Core::SyncEngine& m_engine;
        Network::DriveClient& m_client;
        Storage::SaveManager& m_saveManager;

        int m_selectedCard;
        int m_lastTopColumn;
        bool m_lastConfigured;
        u64 m_dataRevision = 1;

        FocusLerp m_focusLerp;
        PressFlash m_pressFlash;

        std::string m_profileLabel;
        std::vector<Storage::GameSaveInfo> m_detectedGames;
        std::time_t m_lastBackupTime;

        std::array<FooterHitBox, 6> m_footerHits{};
        size_t m_footerHitCount;
    };

} // namespace UI
