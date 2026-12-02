#pragma once
#include "renderer2d.hpp"
#include "texture_cache.hpp"
#include "../core/sync_intelligence.hpp"
#include "../storage/save_manager.hpp"
#include "../network/drive_client.hpp"
#include <array>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace UI {

    struct RestoreCandidate {
        Network::DriveFileInfo driveFile;
        bool hasLocalSave = false;
        size_t localSizeBytes = 0;
        std::time_t localModifiedTime = 0;
        bool hasLocalCrc = false;
        u32 localCrc = 0;
        Core::SyncConflictStatus conflictStatus = Core::SyncConflictStatus::IN_SYNC;
    };

    enum class RestoreTouchAction {
        NONE,
        RESTORE_SELECTED,
        RESTORE_ALL,
        REFRESH,
        BACK
    };

    class ScreenRestore {
    public:
        ScreenRestore(
            Display& display,
            TextureCache& textures,
            Storage::SaveManager& saveManager,
            Network::DriveClient& client
        );
        ~ScreenRestore();

        void setPreferredTitleId(u64 titleId) noexcept;
        void resetFocusAnimation() noexcept { m_focusLerp.reset(); }
        void triggerPressFlash() noexcept { m_pressFlash.trigger(m_selectedIndex); }
        void refreshAsync();
        void poll();
        void handleInput(u64 kDown);
        RestoreTouchAction handleTouch(const TouchEvent& touch);
        void renderStatic();
        void renderDynamic();
        void render();

        uint64_t getStaticStateKey() const;
        bool isLoading() const noexcept { return m_loading.load(std::memory_order_relaxed); }
        bool hasSelectedCandidate() const;
        RestoreCandidate getSelectedCandidate() const;

        bool isConflictConfirmOpen() const noexcept { return m_conflictConfirmOpen; }
        int getConflictConfirmFocus() const noexcept { return m_conflictConfirmFocus; }
        void openConflictConfirm() noexcept {
            m_conflictConfirmOpen = true;
            m_conflictConfirmFocus = 0;
            m_dataRevision.fetch_add(1, std::memory_order_relaxed);
        }
        void closeConflictConfirm() noexcept {
            m_conflictConfirmOpen = false;
            m_conflictConfirmFocus = 0;
            m_dataRevision.fetch_add(1, std::memory_order_relaxed);
        }

    private:
        void fetchWorker();
        static std::string formatSize(size_t bytes);

        Display& m_display;
        TextureCache& m_textures;
        Storage::SaveManager& m_saveManager;
        Network::DriveClient& m_client;

        mutable std::mutex m_mutex;
        std::vector<RestoreCandidate> m_candidates;
        std::string m_errorMessage;
        int m_selectedIndex;
        int m_scrollOffset;
        u64 m_preferredTitleId;

        FocusLerp m_focusLerp;
        PressFlash m_pressFlash;

        std::thread m_fetchThread;
        std::atomic<bool> m_loading;
        std::atomic<bool> m_cancelFetch;
        std::atomic<u64> m_dataRevision{1};

        std::array<FooterHitBox, 5> m_footerHits{};
        size_t m_footerHitCount;

        bool m_conflictConfirmOpen = false;
        int m_conflictConfirmFocus = 0;
        Rect m_conflictCancelBtn{};
        Rect m_conflictConfirmBtn{};
    };

} // namespace UI
