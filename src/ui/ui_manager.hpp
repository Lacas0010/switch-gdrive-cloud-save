#pragma once
#include "renderer2d.hpp"
#include "texture_cache.hpp"
#include "screen_main.hpp"
#include "screen_select.hpp"
#include "screen_restore.hpp"
#include "../core/state_machine.hpp"
#include "../core/sync_engine.hpp"
#include "../network/drive_client.hpp"
#include "../network/oauth_manager.hpp"
#include "../network/updater.hpp"
#include "../storage/save_manager.hpp"
#include <array>
#include <string>
#include <vector>

namespace UI {

    class UIManager {
    public:
        UIManager(
            Core::StateMachine& stateMachine,
            Core::SyncEngine& syncEngine,
            Network::DriveClient& driveClient,
            Storage::SaveManager& saveManager,
            Network::Updater& updater
        );
        ~UIManager();

        bool init();
        void cleanup();

        void handleInput(u64 kDown);
        // Retorna true caso o usuário tenha tocado no botão Sair (+)
        bool handleTouch(const TouchEvent& touch);
        void update();
        void render();

        bool shouldExitForReload() const noexcept { return m_exitForReload; }
        u32 getDisplayWidth() const noexcept { return m_display.getWidth(); }
        u32 getDisplayHeight() const noexcept { return m_display.getHeight(); }
        Display& getDisplay() noexcept { return m_display; }
        const Display& getDisplay() const noexcept { return m_display; }
        ScreenMain& getScreenMain() noexcept { return m_screenMain; }
        ScreenSelect& getScreenSelect() noexcept { return m_screenSelect; }
        ScreenRestore& getScreenRestore() noexcept { return m_screenRestore; }

    private:
        Core::SyncEngine& beginOperation() noexcept;
        void goToMain();
        void requestForcedUpload();
        void onRestoreAction(RestoreTouchAction action);
        void openSelectedGameVersions();
        void activateMainCard(int sel);
        void activateSettingsOption(int option);
        uint64_t computeCompositeStaticKey(Core::Screen curScreen) const;
        void renderStaticContent(Core::Screen curScreen);
        void renderDynamicContent(Core::Screen curScreen);
        void renderSettingsStatic();
        void renderSettingsDynamic();
        void renderOAuthModal();
        void renderOperationModalStatic();
        void renderOperationModalDynamic();
        void renderHelpModal();
        void renderUpdateModalStatic();
        void renderUpdateModalDynamic();

        Core::StateMachine& m_stateMachine;
        Core::SyncEngine& m_engine;
        Network::DriveClient& m_client;
        Storage::SaveManager& m_saveManager;
        Network::Updater& m_updater;
        Network::OAuthManager m_oauth;

        Display m_display;
        TextureCache m_textures;
        ScreenMain m_screenMain;
        ScreenSelect m_screenSelect;
        ScreenRestore m_screenRestore;

        bool m_versionsFromCloud = false; // De onde a lista de versões foi aberta
        bool m_forceUploadArmed = false; // Primeiro toque em "Enviar mesmo assim" já ocorreu

        int m_settingsOption;
        FocusLerp m_settingsFocusLerp;
        PressFlash m_settingsPressFlash;
        Rect m_settingsFocusTarget{};
        std::array<FooterHitBox, 4> m_settingsFooterHits{};
        size_t m_settingsFooterHitCount;

        int m_updateModalFocus;
        FocusLerp m_updateFocusLerp;
        PressFlash m_updatePressFlash;
        bool m_updateDismissedThisSession;
        bool m_exitForReload;
        Core::Screen m_updateReturnScreen;
        Rect m_updatePrimaryBtn{};
        Rect m_updateSecondaryBtn{};

        std::string m_updateNotesCachedSource;
        int m_updateNotesCachedWidth = 0;
        std::vector<std::string> m_updateNotesLines;
        int m_updateNotesScroll = 0;
        int m_updateNotesMaxScroll = 0;
        Rect m_updateNotesUpBtn{};
        Rect m_updateNotesDownBtn{};
    };

} // namespace UI
