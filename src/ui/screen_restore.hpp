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
        Storage::SaveKey key; // Save do console que receberia o arquivo
        Core::RestoreSource source = Core::RestoreSource::OWN;
        std::string localPath; // Preenchido = backup do cartão SD, não está no Drive
        bool hasLocalSave = false;
        size_t localSizeBytes = 0;
        std::time_t localModifiedTime = 0;
        bool hasLocalCrc = false;
        u32 localCrc = 0;
        Core::SyncConflictStatus conflictStatus = Core::SyncConflictStatus::IN_SYNC;
    };

    // RESTORE_SELECTED e RESTORE_ALL só são devolvidos depois da confirmação do usuário
    enum class RestoreTouchAction {
        NONE,
        RESTORE_SELECTED,
        RESTORE_ALL,
        REFRESH,
        OPEN_VERSIONS,
        BACK
    };

    enum class RestoreMode {
        CLOUD,   // O backup atual de cada jogo
        VERSIONS // Versões antigas de um jogo: histórico do Drive e backups do cartão SD
    };

    enum class RestoreConfirm {
        NONE,
        SELECTED,
        ALL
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

        // Trocam o conteúdo da tela e iniciam a consulta em segundo plano
        void showCloud(u64 preferredTitleId = 0);
        void showVersions(const Storage::SaveKey& key, const std::string& historyOwner);
        RestoreMode getMode() const noexcept { return m_mode; }
        u64 getVersionsTitleId() const noexcept { return m_versionsKey.titleId; }
        void resetFocusAnimation() noexcept { m_focusLerp.reset(); }
        void triggerPressFlash() noexcept { m_pressFlash.trigger(m_selectedIndex); }
        void refreshAsync();
        // Interrompe a consulta em segundo plano sem bloquear a interface
        void cancelFetch() noexcept;
        void poll();
        RestoreTouchAction handleInput(u64 kDown);
        RestoreTouchAction handleTouch(const TouchEvent& touch);
        void renderStatic();
        void renderDynamic();
        void render();

        uint64_t getStaticStateKey() const;
        bool isLoading() const noexcept { return m_loading.load(std::memory_order_relaxed); }
        bool hasSelectedCandidate() const;
        RestoreCandidate getSelectedCandidate() const;

        std::string getErrorMessage() const {
            std::lock_guard<std::mutex> lock(m_mutex);
            return m_errorMessage;
        }
        RestoreConfirm getConfirm() const noexcept { return m_confirm; }
        // Pedem confirmação; a restauração em si só começa em confirmPending()
        void requestSelected();
        void requestAll();
        void closeConfirm() noexcept;

    private:
        void openConfirm(RestoreConfirm kind) noexcept;
        RestoreTouchAction confirmPending() noexcept;
        void show(RestoreMode mode, const Storage::SaveKey& key, std::string owner, u64 preferredTitleId);
        void fetchWorker(RestoreMode mode, Storage::SaveKey key, std::string owner);
        bool fetchCloud(std::vector<RestoreCandidate>& out, std::string& outError);
        bool fetchVersions(const Storage::SaveKey& key, const std::string& owner, std::vector<RestoreCandidate>& out, std::string& outError);
        static std::string formatSize(size_t bytes);

        Display& m_display;
        TextureCache& m_textures;
        Storage::SaveManager& m_saveManager;
        Network::DriveClient& m_client;

        mutable std::mutex m_mutex;
        std::vector<RestoreCandidate> m_candidates;
        std::string m_errorMessage;
        RestoreMode m_mode = RestoreMode::CLOUD;
        Storage::SaveKey m_versionsKey{};
        std::string m_versionsOwner;
        int m_selectedIndex;
        int m_scrollOffset;
        u64 m_preferredTitleId;

        FocusLerp m_focusLerp;
        PressFlash m_pressFlash;

        std::thread m_fetchThread;
        std::atomic<bool> m_loading;
        std::atomic<bool> m_cancelFetch;
        bool m_refreshPending = false;
        std::atomic<u64> m_dataRevision{1};

        std::array<FooterHitBox, 5> m_footerHits{};
        size_t m_footerHitCount;

        RestoreConfirm m_confirm = RestoreConfirm::NONE;
        int m_confirmFocus = 0; // 0 = Cancelar (padrão), 1 = Restaurar
        Rect m_confirmCancelBtn{};
        Rect m_confirmOkBtn{};
    };

} // namespace UI
