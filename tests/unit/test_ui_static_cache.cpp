#include "app_fixture.hpp"
#include "catch.hpp"
#include "utils/time_util.hpp"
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

using namespace TestFs;

namespace {

    std::unordered_map<const Network::Updater*, Network::UpdateProgress>& updaterStates() {
        static std::unordered_map<const Network::Updater*, Network::UpdateProgress> s;
        return s;
    }

    constexpr u64 kLocalGames[] = {
        0x0100F2C0115B6000ULL, 0x01007EF00011E000ULL, 0x0100000000010000ULL, 0x01006A800016E000ULL,
        0x0100E95004038000ULL, 0x0100A3D008C5C000ULL, 0x010028600EBDA000ULL
    };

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
// Só o atualizador e as capas são substituídos; todo o resto é o código do app
// ============================================================================
namespace Network {

    Updater::Updater(std::string targetNroPath, std::string currentVersion)
        : m_targetNroPath(std::move(targetNroPath)),
          m_currentVersion(std::move(currentVersion)),
          m_isBusy(false),
          m_cancelRequested(false) {
        updaterStates()[this] = UpdateProgress{};
    }

    Updater::~Updater() {
        updaterStates().erase(this);
    }

    bool Updater::startCheckAsync(bool) { return true; }
    bool Updater::startDownloadAndApplyAsync() { return true; }
    void Updater::requestCancel() noexcept {}
    void Updater::poll() {}

    UpdateProgress Updater::getProgress() const {
        auto it = updaterStates().find(this);
        if (it != updaterStates().end()) return it->second;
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
        if (const GameMetadata* cached = m_cache.find(titleId)) return *cached;
        GameMetadata meta{};
        loadControlData(titleId, meta);
        return m_cache.insert(titleId, std::move(meta));
    }

    std::string TextureCache::getTitleName(u64 titleId) {
        return getGameMetadata(titleId).name;
    }

} // namespace UI

// ============================================================================
// Harness de Comparação Pixel a Pixel (Modo Sem Cache vs. Modo Com Cache)
// ============================================================================
namespace {

    struct Side {
        FakeDrive drive;
        Core::StateMachine sm;
        Network::DriveClient client;
        Storage::SaveManager save;
        Core::SyncEngine engine;
        Network::Updater updater;
        UI::UIManager ui;

        Side()
            : client(std::make_unique<FakeDriveTransport>(drive)),
              engine(client, save, sm),
              updater("sdmc:/switch/gdrive-sync/gdrive-sync.nro", "0.3.0"),
              ui(sm, engine, client, save, updater) {
            REQUIRE(ui.init());
        }

        ~Side() { drive.hold = false; }

        // Nuvem: igual, mais nova, mais antiga, só na nuvem e o bastante para a barra de rolagem
        void fillCloud() {
            const std::string root = drive.folder("Switch Saves");
            const std::string owner = Storage::formatUid(activeUid());
            auto put = [&](u64 tid, const std::string& data, long long when) {
                cloudSave(drive, Network::DriveClient::rootFileName(tid, owner), root, {{"p.sav", data}}).modified = when;
            };
            put(kLocalGames[0], "OUTRO", 1760007200);
            put(kLocalGames[1], "OUTRO", 1760005400);
            put(kLocalGames[2], "LOCAL", 1760001200);
            put(kLocalGames[3], "OUTRO", 1760000300);
            put(kLocalGames[4], "OUTRO", 1760000600);
            put(0x01009B90006DC000ULL, "NOVO", 1760009000);
        }

        void touch(int x, int y) { ui.handleTouch(UI::TouchEvent{true, x, y}); }
        // Percorre o rodapé até a condição ocorrer: não depende da posição exata dos botões
        template <typename Fn>
        bool tapFooterUntil(Fn&& done) {
            const int w = static_cast<int>(ui.getDisplayWidth());
            const int y = static_cast<int>(ui.getDisplayHeight()) - ui.getDisplay().s(28);
            for (int x = w - 5; x > w / 3; x -= 20) {
                touch(x, y);
                if (done()) return true;
            }
            return false;
        }
        void waitRestoreList() {
            for (int i = 0; i < 5000; ++i) {
                ui.update(); // Recomeça uma consulta que ficou pendente
                if (!ui.getScreenRestore().isLoading()) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            REQUIRE_FALSE(ui.getScreenRestore().isLoading());
        }
        void waitEngine() {
            for (int i = 0; i < 20000 && engine.isRunning(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            ui.update();
            REQUIRE_FALSE(engine.isRunning());
        }
        void openRestore() {
            ui.getScreenRestore().refreshAsync();
            sm.setScreen(Core::Screen::RESTORE_SELECT);
            waitRestoreList();
            ui.render();
        }
    };

    struct ConsoleSaves {
        FakeSaveFs fs{"tests_tmp_ui"};
        ConsoleSaves() {
            writeConfig();
            std::time_t t = 1760003600;
            for (u64 tid : kLocalGames) fs.add(mine(tid), {{"p.sav", "LOCAL"}}, t -= 600);
        }
    };

    struct UiPair {
        ConsoleSaves saves;
        Side a;
        Side b;
        Core::StateMachine& smA = a.sm;
        Core::StateMachine& smB = b.sm;
        Core::SyncEngine& engineA = a.engine;
        Core::SyncEngine& engineB = b.engine;
        UI::UIManager& uiA = a.ui;
        UI::UIManager& uiB = b.ui;

        UiPair(u32 width, u32 height) {
            a.fillCloud();
            b.fillCloud();
            uiA.getDisplay().setResolution(width, height);
            uiB.getDisplay().setResolution(width, height);
            uiA.getDisplay().setStaticCacheEnabled(false);
            uiB.getDisplay().setStaticCacheEnabled(true);
            uiB.getDisplay().resetStaticCacheStats();
        }

        void hold(bool on) {
            a.drive.hold = on;
            b.drive.hold = on;
        }

        void setUpdateProgress(const Network::UpdateProgress& prog) {
            updaterStates()[&a.updater] = prog;
            updaterStates()[&b.updater] = prog;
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
            a.waitRestoreList();
            b.waitRestoreList();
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
        // Clica no botão "Testar Conexão" (primeira ação) com o servidor sem responder
        pair.hold(true);
        int settingsBtnY = dispA.s(82 + 222 + 16 + 20);
        pair.touchBoth(dispA.s(120), settingsBtnY);
        pair.renderBothAndAssertEqual();

        // 4. OPERATION_PROGRESS: executando (shimmer + % dinâmicos mantêm cache hit!) e resumo final
        dispB.resetStaticCacheStats();
        for (int f = 0; f < 3; ++f) {
            pair.renderBothAndAssertEqual();
        }
        REQUIRE(pair.engineA.isRunning());
        for (int f = 0; f < 3; ++f) {
            pair.renderBothAndAssertEqual();
        }
        REQUIRE(dispB.getStaticCacheHits() >= 4ULL);
        // Servidor responde: resumo final
        pair.hold(false);
        pair.a.waitEngine();
        pair.b.waitEngine();
        REQUIRE(pair.engineA.getSummary().success);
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

        // Abre e fecha a confirmação de restauração
        pair.uiA.getScreenRestore().requestSelected();
        pair.uiB.getScreenRestore().requestSelected();
        for (int f = 0; f < 3; ++f) {
            pair.renderBothAndAssertEqual();
        }
        pair.uiA.getScreenRestore().closeConfirm();
        pair.uiB.getScreenRestore().closeConfirm();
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

// ============================================================================
// Fluxos por toque: o mesmo caminho de confirmação atende toque e botões
// ============================================================================
namespace {

    void tapConfirm(Side& s, bool accept) {
        auto& d = s.ui.getDisplay();
        const int right = (static_cast<int>(d.getWidth()) + d.s(680)) / 2 - d.s(30);
        const int y = (static_cast<int>(d.getHeight()) + d.s(310)) / 2 - d.s(76) + d.s(23);
        s.touch(accept ? right - d.s(100) : right - d.s(210 + 16 + 90), y);
    }

    void tapCard(Side& s, int row) {
        auto& d = s.ui.getDisplay();
        s.touch(d.s(300), d.s(82 + 49 + row * 110));
    }

} // namespace

TEST_CASE("Restauracao individual sempre pede confirmacao, em qualquer estado", "[ui][restore]") {
    ConsoleSaves saves;
    Side s;
    s.fillCloud();
    s.openRestore();
    for (int row = 0; row < 5; ++row) {
        tapCard(s, row);
        if (s.ui.getScreenRestore().getConfirm() == UI::RestoreConfirm::NONE) tapCard(s, row);
        REQUIRE(s.ui.getScreenRestore().getConfirm() == UI::RestoreConfirm::SELECTED);
        REQUIRE_FALSE(s.engine.isRunning());
        s.ui.render();
        tapConfirm(s, false);
        REQUIRE(s.ui.getScreenRestore().getConfirm() == UI::RestoreConfirm::NONE);
        REQUIRE(s.sm.getScreen() == Core::Screen::RESTORE_SELECT);
    }
    REQUIRE(s.drive.requests("alt=media") == 0U);

    // Primeira linha: a mais recente da nuvem, que não existe no console
    tapCard(s, 0);
    tapCard(s, 0);
    s.ui.render();
    tapConfirm(s, true);
    s.waitEngine();
    REQUIRE(s.engine.getSummary().successCount == 1);
    REQUIRE(saves.fs.content(mine(0x01009B90006DC000ULL), "p.sav") == "NOVO");
}

TEST_CASE("Restaurar Todos pede confirmacao antes de comecar", "[ui][restore]") {
    ConsoleSaves saves;
    Side s;
    s.fillCloud();
    s.openRestore();
    REQUIRE(s.tapFooterUntil([&]() { return s.ui.getScreenRestore().getConfirm() == UI::RestoreConfirm::SELECTED; }));
    s.ui.getScreenRestore().closeConfirm();
    bool all = false;
    const int y = static_cast<int>(s.ui.getDisplayHeight()) - s.ui.getDisplay().s(28);
    for (int x = static_cast<int>(s.ui.getDisplayWidth()) - 5; x > 300 && !all; x -= 20) {
        s.touch(x, y);
        all = s.ui.getScreenRestore().getConfirm() == UI::RestoreConfirm::ALL;
        if (!all) s.ui.getScreenRestore().closeConfirm();
    }
    REQUIRE(all);
    REQUIRE_FALSE(s.engine.isRunning());
    s.ui.render();
    tapConfirm(s, true);
    s.waitEngine();
    // Só o jogo ausente é criado; saves diferentes sem referência ficam como estão
    const auto sum = s.engine.getSummary();
    REQUIRE(sum.successCount == 1);
    REQUIRE(sum.skippedCount == 1);
    REQUIRE(sum.keptCount == 4);
    for (u64 tid : kLocalGames) REQUIRE(saves.fs.content(mine(tid), "p.sav") == "LOCAL");
    s.ui.render();
}

TEST_CASE("Sair da tela ou iniciar operacao interrompe a consulta em andamento", "[ui][restore]") {
    ConsoleSaves saves;
    Side s;
    s.fillCloud();
    s.drive.hold = true;
    s.ui.getScreenRestore().refreshAsync();
    s.sm.setScreen(Core::Screen::RESTORE_SELECT);
    s.ui.render();
    s.ui.getScreenRestore().requestAll(); // Sem lista não há o que confirmar
    REQUIRE(s.ui.getScreenRestore().getConfirm() == UI::RestoreConfirm::NONE);
    const auto t0 = std::chrono::steady_clock::now();
    s.tapFooterUntil([&]() { return s.sm.getScreen() == Core::Screen::MAIN; });
    for (int x = 300; x > 0 && s.sm.getScreen() != Core::Screen::MAIN; x -= 10) {
        s.touch(x, static_cast<int>(s.ui.getDisplayHeight()) - s.ui.getDisplay().s(28));
    }
    REQUIRE(s.sm.getScreen() == Core::Screen::MAIN);
    REQUIRE(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(500));
    s.waitRestoreList(); // Termina mesmo com o servidor mudo
    REQUIRE_FALSE(s.ui.getScreenRestore().hasSelectedCandidate());
    s.drive.hold = false;
}

TEST_CASE("Erro ao listar aparece na tela em vez de lista vazia", "[ui][restore]") {
    ConsoleSaves saves;
    Side s;
    s.fillCloud();
    s.openRestore();
    REQUIRE(s.ui.getScreenRestore().hasSelectedCandidate());
    const uint64_t before = s.ui.getScreenRestore().getStaticStateKey();
    s.drive.fault = [](const Network::HttpRequest&) { return 500; };
    s.openRestore();
    REQUIRE_FALSE(s.ui.getScreenRestore().hasSelectedCandidate());
    REQUIRE(s.ui.getScreenRestore().getErrorMessage().find("HTTP 500") != std::string::npos);
    REQUIRE(s.ui.getScreenRestore().getStaticStateKey() != before);
}

TEST_CASE("Envio bloqueado por queda de tamanho pode ser liberado em dois toques", "[ui][force]") {
    ConsoleSaves saves;
    saves.fs.play(mine(kLocalGames[0]), "p.sav", std::string(5000, 'x'), 1760003600);
    Side s;
    REQUIRE(s.engine.startBackup({mine(kLocalGames[0])}));
    s.waitEngine();
    REQUIRE(s.engine.getSummary().successCount == 1);
    saves.fs.play(mine(kLocalGames[0]), "p.sav", "x", 1760003700);
    REQUIRE(s.engine.startBackup({mine(kLocalGames[0])}));
    s.waitEngine();
    REQUIRE(s.engine.getSummary().sizeDropBlocked.size() == 1U);
    s.ui.render();

    auto& d = s.ui.getDisplay();
    const int x = static_cast<int>(d.getWidth()) / 2 - d.s(250);
    const int y = (static_cast<int>(d.getHeight()) + d.s(410)) / 2 - d.s(28);
    const size_t sent = s.drive.uploadedBytes;
    s.touch(x, y);
    REQUIRE_FALSE(s.engine.isRunning());
    REQUIRE(s.sm.getScreen() == Core::Screen::OPERATION_PROGRESS);
    s.ui.render();
    s.touch(x, y);
    s.waitEngine();
    REQUIRE(s.engine.getSummary().successCount == 1);
    REQUIRE(s.drive.uploadedBytes > sent);
    s.touch(x, y); // Sem bloqueio pendente, o toque apenas fecha
    REQUIRE(s.sm.getScreen() == Core::Screen::MAIN);
}

TEST_CASE("Login Google nao trava a tela com o servidor mudo", "[ui][oauth]") {
    ConsoleSaves saves;
    Side s;
    s.drive.hold = true;
    s.sm.setScreen(Core::Screen::SETTINGS);
    s.ui.render();
    auto& d = s.ui.getDisplay();
    const auto t0 = std::chrono::steady_clock::now();
    s.touch(d.s(120), d.s(82 + 222 + 16 + 74 + 12 + 20));
    s.ui.update();
    REQUIRE(s.sm.getScreen() == Core::Screen::OAUTH_MODAL);
    s.touch(2, 2); // Fora da janela: cancela
    s.ui.update();
    REQUIRE(s.sm.getScreen() == Core::Screen::MAIN);
    REQUIRE(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(300));
}

// ============================================================================
// Versões antigas: histórico do Drive e backups do cartão SD
// ============================================================================
namespace {
    constexpr u64 kVersioned = kLocalGames[2]; // Primeiro da lista de jogos

    // Três versões na nuvem e uma cópia no cartão SD do primeiro jogo
    void makeVersions(Side& s, ConsoleSaves& saves) {
        const auto key = mine(kVersioned);
        std::time_t t = 1780000000;
        for (const char* v : {"V1", "V2", "V3"}) {
            saves.fs.play(key, "p.sav", v, t);
            Utils::TimeUtil::fixedNowRef() = t += 1000;
            REQUIRE(s.engine.startBackup({key}));
            s.waitEngine();
            REQUIRE(s.engine.getSummary().successCount == 1);
        }
        saves.fs.play(key, "p.sav", "SO_LOCAL", t);
        Utils::TimeUtil::fixedNowRef() = t += 1000;
        std::vector<Network::DriveFileInfo> list;
        REQUIRE(s.client.listDriveSaves(list));
        REQUIRE(s.engine.startSingleRestore(key, list[0]));
        s.waitEngine();
        REQUIRE(saves.fs.content(key, "p.sav") == "V3");
        Utils::TimeUtil::fixedNowRef() = 0;
    }

    void openVersions(Side& s) {
        s.ui.getScreenSelect().refreshGames();
        s.sm.setScreen(Core::Screen::GAME_SELECT);
        s.ui.render();
        const u64 tid = kVersioned;
        for (int row = 0; row < 5 && s.ui.getScreenSelect().getSelectedTitleId() != tid; ++row) {
            s.touch(s.ui.getDisplay().s(300), s.ui.getDisplay().s(82 + 47 + row * 106));
            if (s.sm.getScreen() != Core::Screen::GAME_SELECT) break;
        }
        REQUIRE(s.ui.getScreenSelect().getSelectedTitleId() == tid);
        const auto open = [&]() { return s.sm.getScreen() == Core::Screen::RESTORE_SELECT || s.engine.isRunning(); };
        const int y = static_cast<int>(s.ui.getDisplayHeight()) - s.ui.getDisplay().s(28);
        for (int x = static_cast<int>(s.ui.getDisplayWidth()) - s.ui.getDisplay().s(220); x > 300 && !open(); x -= 20) s.touch(x, y);
        REQUIRE(s.sm.getScreen() == Core::Screen::RESTORE_SELECT);
        REQUIRE(s.ui.getScreenRestore().getMode() == UI::RestoreMode::VERSIONS);
        s.waitRestoreList();
        s.ui.render();
    }
} // namespace

TEST_CASE("Versoes - lista nuvem e cartao SD e restaura cada uma", "[ui][versions]") {
    ConsoleSaves saves;
    Side s;
    const auto key = mine(kVersioned);
    makeVersions(s, saves);
    Storage::ManifestEntry before;
    REQUIRE(s.save.manifest().getEntry(Storage::ownerTag(key), key.titleId, before));

    openVersions(s);
    // Da mais nova para a mais antiga: cartão SD, V3 (igual ao console), V2, V1
    auto candidateAt = [&](int row) {
        if (row > 0) { tapCard(s, row); s.ui.getScreenRestore().closeConfirm(); }
        return s.ui.getScreenRestore().getSelectedCandidate();
    };
    REQUIRE_FALSE(candidateAt(0).localPath.empty());
    REQUIRE(candidateAt(1).conflictStatus == Core::SyncConflictStatus::IN_SYNC);
    REQUIRE(candidateAt(2).localPath.empty());
    REQUIRE(candidateAt(3).localPath.empty());

    // V1, pelo histórico do Drive
    s.ui.getScreenRestore().requestAll(); // "Todos" não existe aqui
    REQUIRE(s.ui.getScreenRestore().getConfirm() == UI::RestoreConfirm::NONE);
    tapCard(s, 3);
    REQUIRE(s.ui.getScreenRestore().getConfirm() == UI::RestoreConfirm::SELECTED);
    s.ui.render();
    tapConfirm(s, true);
    s.waitEngine();
    REQUIRE(s.engine.getSummary().successCount == 1);
    REQUIRE(saves.fs.content(key, "p.sav") == "V1");
    // Versão antiga não vira referência: "Restaurar Todos" não passa a tratá-la como já salva
    Storage::ManifestEntry after;
    REQUIRE(s.save.manifest().getEntry(Storage::ownerTag(key), key.titleId, after));
    REQUIRE(after.lastSyncedCrc32 == before.lastSyncedCrc32);
}

TEST_CASE("Versoes - backup do cartao SD funciona sem internet", "[ui][versions]") {
    ConsoleSaves saves;
    Side s;
    const auto key = mine(kVersioned);
    makeVersions(s, saves);
    s.drive.fault = [](const Network::HttpRequest&) { return -1; };
    openVersions(s);
    REQUIRE(s.ui.getScreenRestore().hasSelectedCandidate());
    REQUIRE_FALSE(s.ui.getScreenRestore().getErrorMessage().empty());
    REQUIRE_FALSE(s.ui.getScreenRestore().getSelectedCandidate().localPath.empty());
    tapCard(s, 0);
    s.ui.render();
    tapConfirm(s, true);
    s.waitEngine();
    REQUIRE(s.engine.getSummary().successCount == 1);
    REQUIRE(saves.fs.content(key, "p.sav") == "SO_LOCAL");
    // A própria troca guardou o que estava antes
    REQUIRE(Storage::SaveManager::listLocalBackups(key).size() == 2U);
}

TEST_CASE("Versoes - trocar de lista no meio da consulta nao mistura resultados", "[ui][versions]") {
    ConsoleSaves saves;
    Side s;
    s.fillCloud();
    s.drive.hold = true;
    s.ui.getScreenRestore().showCloud();
    s.sm.setScreen(Core::Screen::RESTORE_SELECT);
    s.ui.getScreenRestore().showVersions(mine(kLocalGames[0]), Storage::ownerTag(mine(kLocalGames[0])));
    s.drive.hold = false;
    s.waitRestoreList();
    REQUIRE(s.ui.getScreenRestore().getMode() == UI::RestoreMode::VERSIONS);
    REQUIRE_FALSE(s.ui.getScreenRestore().hasSelectedCandidate()); // Este jogo ainda não tem versões
    s.ui.render();
    s.ui.getScreenRestore().showCloud(kLocalGames[2]);
    s.waitRestoreList();
    REQUIRE(s.ui.getScreenRestore().getSelectedCandidate().key.titleId == kLocalGames[2]);
}

TEST_CASE("Consulta cancelada no meio nao publica lista parcial", "[ui][restore]") {
    ConsoleSaves saves;
    Side s;
    s.fillCloud();
    auto& screen = s.ui.getScreenRestore();
    int mounts = 0;
    // O usuário sai quando metade dos saves já foi comparada
    saves.fs.onMount = [&]() { if (++mounts == 3) screen.cancelFetch(); };
    screen.showCloud();
    for (int i = 0; i < 5000 && screen.isLoading(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    saves.fs.onMount = nullptr;
    REQUIRE(mounts >= 3);
    REQUIRE_FALSE(screen.hasSelectedCandidate());
}

TEST_CASE("Backups locais - identifica dono, arquivos antigos e ignora o resto", "[storage][versions]") {
    ConsoleSaves saves;
    const auto key = mine(kLocalGames[0]);
    const std::string dir = Utils::AppPaths::backups() + "/";
    const std::string tid = "0100F2C0115B6000";
    writeFile(dir + tid + "_" + Storage::ownerTag(key) + "_before_restore_1780000500.zip", "x");
    writeFile(dir + tid + "_before_restore_1780000100.zip", "x");
    writeFile(dir + tid + "_" + Storage::formatUid(uid(0xB)) + "_before_restore_1780000900.zip", "x");
    writeFile(dir + tid + "_" + Storage::formatUid(uid(0x1234567812345678ULL)) + "_before_restore_1780000900.zip", "x");
    writeFile(dir + "0100000000010000_before_restore_1780000900.zip", "x");
    writeFile(dir + tid + "_before_restore_1780000200.zip.tmp", "x");
    const auto list = Storage::SaveManager::listLocalBackups(key);
    REQUIRE(list.size() == 2U);
    REQUIRE(list[0].createdAt == 1780000500);
    REQUIRE(list[0].ownerKnown);
    REQUIRE_FALSE(list[1].ownerKnown);
}
