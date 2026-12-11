#include "catch.hpp"
#include "../../src/common.hpp"
#include "../../src/core/state_machine.hpp"
#include "../../src/core/sync_engine.hpp"
#include "../../src/core/sync_intelligence.hpp"
#include "../../src/network/drive_client.hpp"
#include "../../src/network/oauth_manager.hpp"
#include "../../src/network/updater.hpp"
#include "../../src/storage/save_manager.hpp"
#include "../../src/ui/renderer2d.hpp"
#include "../../src/ui/screen_main.hpp"
#include "../../src/ui/screen_restore.hpp"
#include "../../src/ui/screen_select.hpp"
#include "../../src/ui/texture_cache.hpp"
#include "../../src/ui/ui_manager.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

    struct StubEnvState {
        std::unordered_map<const Network::DriveClient*, bool> driveConfigured;
        std::unordered_map<const Network::DriveClient*, std::vector<Network::DriveFileInfo>> driveSaves;
        std::unordered_map<const Storage::SaveManager*, std::vector<Storage::GameSaveInfo>> localSaves;
        std::unordered_map<const Network::Updater*, Network::UpdateProgress> updaterStates;
        std::unordered_map<const Core::SyncEngine*, int> engineSteps;
    };

    StubEnvState& stubEnv() {
        static StubEnvState s;
        return s;
    }

    std::vector<Storage::GameSaveInfo> makeDefaultLocalSaves() {
        AccountUid uid{};
        uid.uid[0] = 0x1122334455667788ULL;
        uid.uid[1] = 0x99AABBCCDDEEFF00ULL;
        const std::time_t baseTs = 1760000000;
        return {
            {0x0100F2C0115B6000ULL, uid, "1122334455667788", baseTs + 3600, 12U * 1024U * 1024U, 0x11223344U, false},
            {0x01007EF00011E000ULL, uid, "1122334455667788", baseTs + 1800, 8U * 1024U * 1024U, 0x22334455U, false},
            {0x0100000000010000ULL, uid, "1122334455667788", baseTs + 1200, 4U * 1024U * 1024U, 0x33445566U, false},
            {0x01006A800016E000ULL, uid, "1122334455667788", baseTs + 900, 6U * 1024U * 1024U, 0x44556677U, false},
            {0x0100E95004038000ULL, uid, "1122334455667788", baseTs + 600, 2U * 1024U * 1024U, 0x55667788U, false},
            {0x0100A3D008C5C000ULL, uid, "1122334455667788", baseTs + 300, 1536U * 1024U, 0x66778899U, false},
            {0x010028600EBDA000ULL, uid, "1122334455667788", baseTs + 100, 512U * 1024U, 0x778899AAU, false},
        };
    }

    std::vector<Network::DriveFileInfo> makeDefaultDriveSaves() {
        const std::time_t baseTs = 1760000000;
        return {
            // CRC divergente com timestamp diferente
            {"drv-1", "save_0100F2C0115B6000_1122334455667788.zip", baseTs + 7200, 12U * 1024U * 1024U, 0x0100F2C0115B6000ULL, 0x99990001U, true, "", false, 14U * 1024U * 1024U, "Switch-OLED"},
            // Nuvem mais recente com outro CRC
            {"drv-2", "save_01007EF00011E000_1122334455667788.zip", baseTs + 5400, 8U * 1024U * 1024U, 0x01007EF00011E000ULL, 0x88880002U, true, "", false, 10U * 1024U * 1024U, "Switch-OLED"},
            // Sincronizado (mesmo CRC e ts próximo)
            {"drv-3", "save_0100000000010000_1122334455667788.zip", baseTs + 1200, 4U * 1024U * 1024U, 0x0100000000010000ULL, 0x33445566U, true, "", false, 5U * 1024U * 1024U, "Switch-Lite"},
            // Local mais recente
            {"drv-4", "save_01006A800016E000_1122334455667788.zip", baseTs + 300, 6U * 1024U * 1024U, 0x01006A800016E000ULL, 0x77770004U, true, "", false, 7U * 1024U * 1024U, "Switch-OLED"},
            // Novo no console (não está em localSaves)
            {"drv-5", "save_01009B90006DC000_1122334455667788.zip", baseTs + 9000, 3U * 1024U * 1024U, 0x01009B90006DC000ULL, 0x66660005U, true, "", false, 4U * 1024U * 1024U, "Switch-2"},
            // Extra para acionar barra de rolagem (6 itens > kMaxVisible=5)
            {"drv-6", "save_0100E95004038000_1122334455667788.zip", baseTs + 600, 2U * 1024U * 1024U, 0x0100E95004038000ULL, 0x55667788U, true, "", false, 3U * 1024U * 1024U, "Switch-OLED"},
        };
    }

    size_t countDivergentPixels(const std::vector<u32>& a, const std::vector<u32>& b) {
        if (a.size() != b.size()) return std::max(a.size(), b.size());
        size_t diff = 0;
        for (size_t i = 0; i < a.size(); ++i) {
            if (a[i] != b[i]) ++diff;
        }
        return diff;
    }

} // namespace

// ============================================================================
// Implementações determinísticas em ambiente de teste (zero mocks em src/)
// ============================================================================
namespace Network {

    DriveClient::DriveClient()
        : m_folderName("Switch Saves"),
          m_folderId("folder-root"),
          m_clientId("1234567890-abcdef.apps.googleusercontent.com"),
          m_accessToken("ya29.test-access-token"),
          m_refreshToken("1//test-refresh-token"),
          m_maxSnapshots(5) {
        stubEnv().driveConfigured[this] = true;
        stubEnv().driveSaves[this] = makeDefaultDriveSaves();
    }

    DriveClient::~DriveClient() {
        stubEnv().driveConfigured.erase(this);
        stubEnv().driveSaves.erase(this);
    }

    bool DriveClient::loadConfig() { return true; }
    bool DriveClient::saveConfig() { return true; }

    bool DriveClient::isConfigured() const noexcept {
        auto it = stubEnv().driveConfigured.find(this);
        return (it != stubEnv().driveConfigured.end()) ? it->second : false;
    }

    bool DriveClient::testConnection(std::string* outError) {
        if (outError) outError->clear();
        return true;
    }

    void DriveClient::invalidateSessionCaches() noexcept {
        m_tokenExpiresAt.store(0, std::memory_order_relaxed);
        m_rootFolderVerified = false;
        m_folderCache.clear();
    }

    bool DriveClient::refreshAccessToken(std::string* outError, const std::atomic<bool>*, bool) {
        if (outError) outError->clear();
        return true;
    }

    std::string DriveClient::ensureFolderExists(std::string_view, const std::atomic<bool>*) {
        return m_folderId;
    }

    std::string DriveClient::ensureSubFolderExists(std::string_view, std::string_view, const std::atomic<bool>*) {
        return m_folderId;
    }

    bool DriveClient::uploadSaveLockstep(
        u64, std::string_view, std::string_view, u32, std::time_t,
        const std::atomic<bool>*, ProgressCallback, std::string* outError,
        uint64_t, std::string*, std::string*, std::string_view
    ) {
        if (outError) outError->clear();
        return true;
    }

    bool DriveClient::deleteFile(std::string_view, const std::atomic<bool>*) { return true; }
    bool DriveClient::trashFile(std::string_view, const std::atomic<bool>*) { return true; }

    bool DriveClient::downloadFile(
        std::string_view, std::string_view, const std::atomic<bool>*,
        ProgressCallback, std::string* outError
    ) {
        if (outError) outError->clear();
        return true;
    }

    std::vector<DriveFileInfo> DriveClient::listDriveSaves(std::string* outError, const std::atomic<bool>*) {
        if (outError) outError->clear();
        auto it = stubEnv().driveSaves.find(this);
        if (it != stubEnv().driveSaves.end()) return it->second;
        return {};
    }

    std::vector<DriveSnapshotVersion> DriveClient::listGameVersions(
        u64, std::string_view, std::string* outError, const std::atomic<bool>*
    ) {
        if (outError) outError->clear();
        return {};
    }

    std::string DriveClient::findFileInFolder(std::string_view, std::string_view, const std::atomic<bool>*) {
        return "";
    }

    std::string DriveClient::httpGet(std::string_view, std::string_view, const std::atomic<bool>*) { return ""; }
    std::string DriveClient::httpPost(std::string_view, std::string_view, std::string_view, const std::atomic<bool>*) { return ""; }
    std::string DriveClient::httpPatch(std::string_view, std::string_view, std::string_view, const std::atomic<bool>*) { return ""; }
    bool DriveClient::httpDelete(std::string_view, std::string_view, const std::atomic<bool>*) { return true; }
    std::string DriveClient::extractJsonString(std::string_view, std::string_view) { return ""; }
    std::string DriveClient::extractNextPageToken(std::string_view) { return ""; }
    std::vector<DriveFileInfo> DriveClient::parseDriveFilesListResponse(std::string_view) { return {}; }
    std::string DriveClient::urlEncode(std::string_view v) { return std::string(v); }
    CURL* DriveClient::acquireReusableEasyHandle() { return nullptr; }
    CURLcode DriveClient::executeCurlRequest(CURL*, std::string*, const std::atomic<bool>*) { return static_cast<CURLcode>(0); }

    OAuthManager::OAuthManager(DriveClient& client)
        : m_client(client),
          m_state(OAuthState::UNAUTHENTICATED),
          m_pollIntervalSec(5),
          m_lastPollTime(0) {}

    OAuthManager::~OAuthManager() = default;

    bool OAuthManager::startDeviceAuth(std::string* outError) {
        if (outError) outError->clear();
        m_state = OAuthState::AWAITING_USER_CODE;
        m_verificationUrl = "https://www.google.com/device";
        m_userCode = "ABCD-WXYZ";
        m_errorMessage.clear();
        return true;
    }

    OAuthState OAuthManager::pollAuthStatus() {
        return m_state;
    }

    void OAuthManager::cancelAuth() {
        m_state = OAuthState::UNAUTHENTICATED;
        m_userCode.clear();
    }

    Updater::Updater(std::string targetNroPath, std::string currentVersion)
        : m_targetNroPath(std::move(targetNroPath)),
          m_currentVersion(std::move(currentVersion)),
          m_isBusy(false),
          m_cancelRequested(false) {
        stubEnv().updaterStates[this] = UpdateProgress{};
    }

    Updater::~Updater() {
        stubEnv().updaterStates.erase(this);
    }

    bool Updater::startCheckAsync(bool) { return true; }
    bool Updater::startDownloadAndApplyAsync() { return true; }
    void Updater::requestCancel() noexcept {}
    void Updater::poll() {}

    UpdateProgress Updater::getProgress() const {
        auto it = stubEnv().updaterStates.find(this);
        if (it != stubEnv().updaterStates.end()) return it->second;
        return UpdateProgress{};
    }

    std::string Updater::formatByteSize(uint64_t bytes) {
        char buf[64];
        if (bytes < 1024ULL) {
            std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
        } else if (bytes < 1024ULL * 1024ULL) {
            std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(bytes) / 1024.0);
        } else {
            std::snprintf(buf, sizeof(buf), "%.2f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
        }
        return std::string(buf);
    }

} // namespace Network

namespace Storage {

    SaveManager::SaveManager() {
        stubEnv().localSaves[this] = makeDefaultLocalSaves();
    }

    SaveManager::~SaveManager() {
        stubEnv().localSaves.erase(this);
    }

    bool SaveManager::getActiveAccount(AccountUid& outUid) {
        outUid.uid[0] = 0x1122334455667788ULL;
        outUid.uid[1] = 0x99AABBCCDDEEFF00ULL;
        return true;
    }

    std::vector<GameSaveInfo> SaveManager::listAvailableSaves(const AccountUid&) {
        auto it = stubEnv().localSaves.find(this);
        if (it != stubEnv().localSaves.end()) return it->second;
        return {};
    }

    bool SaveManager::getLocalSaveStats(u64 titleId, const AccountUid&, size_t& outBytes, std::time_t& outLastModified) {
        auto it = stubEnv().localSaves.find(this);
        if (it != stubEnv().localSaves.end()) {
            for (const auto& g : it->second) {
                if (g.titleId == titleId) {
                    outBytes = g.sizeBytes;
                    outLastModified = g.lastModified;
                    return true;
                }
            }
        }
        outBytes = 0;
        outLastModified = 0;
        return false;
    }

    std::time_t SaveManager::getLocalSaveTimestamp(u64 titleId, const AccountUid&) {
        auto it = stubEnv().localSaves.find(this);
        if (it != stubEnv().localSaves.end()) {
            for (const auto& g : it->second) {
                if (g.titleId == titleId) return g.lastModified;
            }
        }
        return 0;
    }

    void SaveManager::setLocalSaveTimestamp(u64, std::time_t) {}

    std::string SaveManager::formatUid(const AccountUid&) {
        return "1122334455667788";
    }

    AccountUid SaveManager::parseUid(std::string_view) {
        AccountUid u{};
        u.uid[0] = 0x1122334455667788ULL;
        u.uid[1] = 0x99AABBCCDDEEFF00ULL;
        return u;
    }

} // namespace Storage

namespace Core {

    SyncEngine::SyncEngine(Network::DriveClient& client, Storage::SaveManager& saveManager, StateMachine& stateMachine)
        : m_client(client),
          m_saveManager(saveManager),
          m_stateMachine(stateMachine),
          m_manifest(""),
          m_isRunning(false),
          m_cancelRequested(false),
          m_progress(0.0f),
          m_activeUid{} {
        Storage::SaveManager::getActiveAccount(m_activeUid);
        stubEnv().engineSteps[this] = 0;
    }

    SyncEngine::~SyncEngine() {
        stubEnv().engineSteps.erase(this);
    }

    bool SyncEngine::startFullBackup(bool) {
        m_stateMachine.setScreen(Screen::OPERATION_PROGRESS);
        m_isRunning.store(true);
        m_cancelRequested.store(false);
        m_progress.store(0.25f);
        stubEnv().engineSteps[this] = 0;
        {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_currentGame = "The Legend of Zelda: Tears of the Kingdom";
            m_statusDetail = "Compactando e verificando CRC32 do save...";
            m_summary = OperationSummary{};
        }
        return true;
    }

    bool SyncEngine::startFullRestore() { return startFullBackup(); }
    bool SyncEngine::startSingleBackup(u64, const std::string&, bool) { return startFullBackup(); }
    bool SyncEngine::startSingleRestore(const Network::DriveFileInfo&, const std::string&) { return startFullBackup(); }
    bool SyncEngine::startTestConnection() { return startFullBackup(); }

    void SyncEngine::requestCancel() {
        m_cancelRequested.store(true);
    }

    std::string SyncEngine::getCurrentGame() {
        std::lock_guard<std::mutex> lock(m_statusMutex);
        return m_currentGame;
    }

    std::string SyncEngine::getStatusDetail() {
        std::lock_guard<std::mutex> lock(m_statusMutex);
        return m_statusDetail;
    }

    OperationSummary SyncEngine::getSummary() {
        std::lock_guard<std::mutex> lock(m_statusMutex);
        return m_summary;
    }

    void SyncEngine::poll() {
        if (!m_isRunning.load()) return;
        int& step = stubEnv().engineSteps[this];
        ++step;
        if (step == 1) {
            m_progress.store(0.65f);
        } else {
            m_isRunning.store(false);
            m_progress.store(1.0f);
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_summary.finished = true;
            m_summary.success = true;
            m_summary.totalProcessed = 5;
            m_summary.successCount = 3;
            m_summary.skippedCount = 2;
            m_summary.failCount = 0;
            m_summary.logMessages = {"Pasta Switch Saves sincronizada com sucesso."};
        }
    }

} // namespace Core

namespace UI {

    TextureCache::TextureCache() : m_initialized(false) {}
    TextureCache::~TextureCache() = default;
    void TextureCache::init() { m_initialized = true; }
    void TextureCache::cleanup() { m_cache.clear(); m_initialized = false; }

    bool TextureCache::loadControlData(u64 titleId, GameMetadata& outMeta) {
        outMeta.titleId = titleId;
        switch (titleId) {
            case 0x0100F2C0115B6000ULL: outMeta.name = "The Legend of Zelda: Tears of the Kingdom"; outMeta.version = "1.2.1"; break;
            case 0x01007EF00011E000ULL: outMeta.name = "The Legend of Zelda: Breath of the Wild"; outMeta.version = "1.6.0"; break;
            case 0x0100000000010000ULL: outMeta.name = "Super Mario Odyssey"; outMeta.version = "1.3.0"; break;
            case 0x01006A800016E000ULL: outMeta.name = "Super Smash Bros. Ultimate"; outMeta.version = "13.0.2"; break;
            case 0x01009B90006DC000ULL: outMeta.name = "Metroid Dread"; outMeta.version = "2.1.0"; break;
            case 0x0100E95004038000ULL: outMeta.name = "Hollow Knight"; outMeta.version = "1.4.3.2"; break;
            case 0x0100A3D008C5C000ULL: outMeta.name = "Mario Kart 8 Deluxe"; outMeta.version = "3.0.3"; break;
            default: outMeta.name = "Animal Crossing: New Horizons"; outMeta.version = "2.0.6"; break;
        }
        outMeta.author = "Nintendo";
        outMeta.icon.width = 128;
        outMeta.icon.height = 128;
        outMeta.icon.pixels.assign(128U * 128U, RGBA(44, 88, 128, 255));
        for (int y = 0; y < 128; ++y) {
            for (int x = 0; x < 128; ++x) {
                u8 c = static_cast<u8>((x * 2 + y) & 0xFF);
                outMeta.icon.pixels[static_cast<size_t>(y) * 128U + static_cast<size_t>(x)] =
                    RGBA(c, static_cast<u8>((titleId & 0x3FU) + 90U), static_cast<u8>(200 - (y / 2)), 255);
            }
        }
        outMeta.icon.valid = true;
        return true;
    }

    const GameMetadata& TextureCache::getGameMetadata(u64 titleId) {
        auto it = m_cache.find(titleId);
        if (it != m_cache.end()) return it->second;
        GameMetadata meta{};
        loadControlData(titleId, meta);
        auto [inserted, _] = m_cache.emplace(titleId, std::move(meta));
        return inserted->second;
    }

    std::string TextureCache::getTitleName(u64 titleId) {
        return getGameMetadata(titleId).name;
    }

} // namespace UI

// ============================================================================
// Harness de Comparação Pixel a Pixel (Modo Sem Cache vs. Modo Com Cache)
// ============================================================================
namespace {

    struct UiPair {
        Core::StateMachine smA;
        Core::StateMachine smB;
        Network::DriveClient clientA;
        Network::DriveClient clientB;
        Storage::SaveManager saveA;
        Storage::SaveManager saveB;
        Core::SyncEngine engineA;
        Core::SyncEngine engineB;
        Network::Updater updaterA;
        Network::Updater updaterB;
        UI::UIManager uiA;
        UI::UIManager uiB;

        UiPair(u32 width, u32 height)
            : engineA(clientA, saveA, smA),
              engineB(clientB, saveB, smB),
              updaterA("sdmc:/switch/gdrive-sync/gdrive-sync.nro", "0.3.0"),
              updaterB("sdmc:/switch/gdrive-sync/gdrive-sync.nro", "0.3.0"),
              uiA(smA, engineA, clientA, saveA, updaterA),
              uiB(smB, engineB, clientB, saveB, updaterB) {
            REQUIRE(uiA.init());
            REQUIRE(uiB.init());
            uiA.getDisplay().setResolution(width, height);
            uiB.getDisplay().setResolution(width, height);
            uiA.getDisplay().setStaticCacheEnabled(false);
            uiB.getDisplay().setStaticCacheEnabled(true);
            uiB.getDisplay().resetStaticCacheStats();
        }

        void setUpdateProgress(const Network::UpdateProgress& prog) {
            stubEnv().updaterStates[&updaterA] = prog;
            stubEnv().updaterStates[&updaterB] = prog;
        }

        void renderBothAndAssertEqual(const char* label = "") {
            uiA.update();
            uiB.update();
            uiA.render();
            uiB.render();
            const auto& bufA = uiA.getDisplay().getMockBuffer();
            const auto& bufB = uiB.getDisplay().getMockBuffer();
            size_t diff = countDivergentPixels(bufA, bufB);
            if (diff > 0) {
                u32 w = uiA.getDisplay().getWidth();
                for (size_t i = 0; i < bufA.size() && i < bufB.size(); ++i) {
                    if (bufA[i] != bufB[i]) {
                        std::fprintf(
                            stderr,
                            "[UI_CACHE_DIFF] label=%s scrA=%d scrB=%d res=%ux%u x=%zu y=%zu A=0x%08X B=0x%08X hits=%llu misses=%llu\n",
                            label,
                            static_cast<int>(smA.getScreen()),
                            static_cast<int>(smB.getScreen()),
                            w,
                            uiA.getDisplay().getHeight(),
                            i % w,
                            i / w,
                            bufA[i],
                            bufB[i],
                            static_cast<unsigned long long>(uiB.getDisplay().getStaticCacheHits()),
                            static_cast<unsigned long long>(uiB.getDisplay().getStaticCacheMisses())
                        );
                        REQUIRE(diff == 0);
                        return;
                    }
                }
            }
            REQUIRE(diff == 0);
        }

        void touchBoth(int x, int y) {
            UI::TouchEvent ev{true, x, y};
            uiA.handleTouch(ev);
            uiB.handleTouch(ev);
        }

        void waitRestoreReady() {
            for (int iter = 0; iter < 500; ++iter) {
                uiA.getScreenRestore().poll();
                uiB.getScreenRestore().poll();
                if (!uiA.getScreenRestore().isLoading() && !uiB.getScreenRestore().isLoading()) {
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            REQUIRE_FALSE(uiA.getScreenRestore().isLoading());
            REQUIRE_FALSE(uiB.getScreenRestore().isLoading());
        }
    };

    void runFullMatrixForResolution(u32 w, u32 h) {
        UiPair pair(w, h);
        auto& dispA = pair.uiA.getDisplay();
        auto& dispB = pair.uiB.getDisplay();

        // 1. MAIN: quadro inicial (miss) + 6 quadros ociosos (pulsing dot animado, cache hit)
        pair.renderBothAndAssertEqual("MAIN_init");
        for (int f = 0; f < 6; ++f) {
            pair.renderBothAndAssertEqual("MAIN_idle");
        }
        REQUIRE(dispB.getStaticCacheHits() >= 6ULL);

        // Valida invalidacao de PressFlash e retorno ao cache hit na MAIN
        pair.uiA.getScreenMain().triggerPressFlash();
        pair.uiB.getScreenMain().triggerPressFlash();
        for (int f = 0; f < 5; ++f) {
            pair.renderBothAndAssertEqual("MAIN_flash");
        }

        // 2. HELP_MODAL: abre e fecha verificando ausência de ghosting no framebuffer
        pair.smA.setScreen(Core::Screen::HELP_MODAL);
        pair.smB.setScreen(Core::Screen::HELP_MODAL);
        dispB.resetStaticCacheStats();
        for (int f = 0; f < 4; ++f) {
            pair.renderBothAndAssertEqual();
        }
        REQUIRE(dispB.getStaticCacheHits() >= 3ULL);
        pair.smA.setScreen(Core::Screen::MAIN);
        pair.smB.setScreen(Core::Screen::MAIN);
        pair.renderBothAndAssertEqual();

        // 3. SETTINGS: renderização inicial, hits em repouso e alternância de opção
        pair.smA.setScreen(Core::Screen::SETTINGS);
        pair.smB.setScreen(Core::Screen::SETTINGS);
        dispB.resetStaticCacheStats();
        for (int f = 0; f < 5; ++f) {
            pair.renderBothAndAssertEqual();
        }
        REQUIRE(dispB.getStaticCacheHits() >= 4ULL);
        // Clica no botão "Testar Conexão" (primeira ação)
        int settingsBtnY = dispA.s(82 + 222 + 16 + 20);
        pair.touchBoth(dispA.s(120), settingsBtnY);
        pair.renderBothAndAssertEqual();

        // 4. OPERATION_PROGRESS: executando (shimmer + % dinâmicos mantêm cache hit!) e resumo final
        dispB.resetStaticCacheStats();
        for (int f = 0; f < 3; ++f) {
            pair.renderBothAndAssertEqual();
        }
        // poll 1 -> progresso sobe para 0.65f (ainda cache hit!)
        pair.engineA.poll();
        pair.engineB.poll();
        for (int f = 0; f < 3; ++f) {
            pair.renderBothAndAssertEqual();
        }
        REQUIRE(dispB.getStaticCacheHits() >= 4ULL);
        // poll 2 -> finaliza mostrando resumo (inclui skippedCount = 2)
        pair.engineA.poll();
        pair.engineB.poll();
        for (int f = 0; f < 3; ++f) {
            pair.renderBothAndAssertEqual();
        }

        // 5. GAME_SELECT: lista de jogos locais com scrollbar e FocusLerp
        pair.uiA.getScreenSelect().refreshGames();
        pair.uiB.getScreenSelect().refreshGames();
        pair.smA.setScreen(Core::Screen::GAME_SELECT);
        pair.smB.setScreen(Core::Screen::GAME_SELECT);
        dispB.resetStaticCacheStats();
        for (int f = 0; f < 5; ++f) {
            pair.renderBothAndAssertEqual();
        }
        REQUIRE(dispB.getStaticCacheHits() >= 4ULL);
        // Rola lista para baixo no botão de seta da barra de rolagem
        int scrollX = static_cast<int>(w) - dispA.s(76) + dispA.s(20);
        int footerY = static_cast<int>(h) - dispA.s(56);
        pair.touchBoth(scrollX, footerY - dispA.s(50));
        pair.renderBothAndAssertEqual();
        pair.renderBothAndAssertEqual();

        // 6. RESTORE_SELECT: lista do Drive com Conflito divergente + modal de confirmação
        pair.uiA.getScreenRestore().refreshAsync();
        pair.uiB.getScreenRestore().refreshAsync();
        pair.waitRestoreReady();
        pair.smA.setScreen(Core::Screen::RESTORE_SELECT);
        pair.smB.setScreen(Core::Screen::RESTORE_SELECT);
        dispB.resetStaticCacheStats();
        for (int f = 0; f < 5; ++f) {
            pair.renderBothAndAssertEqual();
        }
        REQUIRE(dispB.getStaticCacheHits() >= 4ULL);

        // Abre e fecha modal de confirmação de conflito divergente
        pair.uiA.getScreenRestore().openConflictConfirm();
        pair.uiB.getScreenRestore().openConflictConfirm();
        for (int f = 0; f < 3; ++f) {
            pair.renderBothAndAssertEqual();
        }
        pair.uiA.getScreenRestore().closeConflictConfirm();
        pair.uiB.getScreenRestore().closeConflictConfirm();
        for (int f = 0; f < 3; ++f) {
            pair.renderBothAndAssertEqual();
        }

        // 7. UPDATE_MODAL: CHECKING -> UPDATE_AVAILABLE (notas + scroll) -> DOWNLOADING -> UP_TO_DATE
        Network::UpdateProgress updProg{};
        updProg.state = Network::UpdateState::CHECKING;
        updProg.checkWasManual = true;
        pair.setUpdateProgress(updProg);
        pair.smA.setScreen(Core::Screen::UPDATE_MODAL);
        pair.smB.setScreen(Core::Screen::UPDATE_MODAL);
        dispB.resetStaticCacheStats();
        for (int f = 0; f < 4; ++f) {
            pair.renderBothAndAssertEqual();
        }
        REQUIRE(dispB.getStaticCacheHits() >= 3ULL);

        updProg.state = Network::UpdateState::UPDATE_AVAILABLE;
        updProg.release.tagName = "v0.3.0";
        updProg.release.assetName = "gdrive-sync.nro";
        updProg.release.assetSize = 4821904ULL;
        updProg.release.releaseNotes =
            "Novidades da versao 0.3.0:\n"
            "• Blindagem RTC e deteccao preventiva de espaco no cartao SD antes da extracao PKZIP.\n"
            "• Cache persistente de camada estatica para interface fluida a 60 FPS sem redesenhar fundos.\n"
            "• Upload retomavel em blocos de 2 MB com pool keep-alive compartilhado via CURLSH.\n"
            "• Deteccao de conflito divergente e garbage collection automatica de snapshots.\n"
            "• Sanitizacao de notas de lancamento Markdown com quebra de linha proporcional por pixel.";
        pair.setUpdateProgress(updProg);
        dispB.resetStaticCacheStats();
        for (int f = 0; f < 4; ++f) {
            pair.renderBothAndAssertEqual();
        }
        REQUIRE(dispB.getStaticCacheHits() >= 3ULL);

        // Clica no chevron de descer notas
        int modalW = dispA.s(760);
        int modalH = dispA.s(440);
        int modalX = (static_cast<int>(w) - modalW) / 2;
        int modalY = (static_cast<int>(h) - modalH) / 2;
        int downChevronX = modalX + modalW - dispA.s(32) - dispA.s(22);
        int downChevronY = modalY + dispA.s(126) + dispA.s(162) - dispA.s(22);
        pair.touchBoth(downChevronX, downChevronY);
        pair.renderBothAndAssertEqual();

        // DOWNLOADING avançando bytesDownloaded -> camada estática DEVE continuar em Cache Hit!
        updProg.state = Network::UpdateState::DOWNLOADING;
        updProg.totalBytes = 4000000ULL;
        updProg.bytesDownloaded = 1000000ULL;
        pair.setUpdateProgress(updProg);
        dispB.resetStaticCacheStats();
        pair.renderBothAndAssertEqual(); // miss ao trocar para DOWNLOADING
        updProg.bytesDownloaded = 2400000ULL;
        pair.setUpdateProgress(updProg);
        pair.renderBothAndAssertEqual(); // hit mesmo com progresso avançando!
        updProg.bytesDownloaded = 3600000ULL;
        pair.setUpdateProgress(updProg);
        pair.renderBothAndAssertEqual(); // hit!
        REQUIRE(dispB.getStaticCacheHits() >= 2ULL);

        // Retorno limpo para MAIN
        pair.smA.setScreen(Core::Screen::MAIN);
        pair.smB.setScreen(Core::Screen::MAIN);
        pair.renderBothAndAssertEqual();
    }

} // namespace

TEST_CASE("Static UI layer cache is pixel-equivalent in 720p handheld", "[ui][cache][720p]") {
    runFullMatrixForResolution(1280U, 720U);
}

TEST_CASE("Static UI layer cache is pixel-equivalent in 1080p docked", "[ui][cache][1080p]") {
    runFullMatrixForResolution(1920U, 1080U);
}
