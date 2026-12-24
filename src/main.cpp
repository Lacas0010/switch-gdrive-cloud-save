#include "common.hpp"
#include "core/state_machine.hpp"
#include "core/sync_engine.hpp"
#include "network/drive_client.hpp"
#include "network/updater.hpp"
#include "storage/save_manager.hpp"
#include "ui/ui_manager.hpp"
#include "utils/log.hpp"
#include "utils/title_resolver.hpp"
#include <cstdio>
#include <cstring>
#include <string>

#ifdef __SWITCH__
#include <switch.h>
#endif

int main(int argc, char* argv[]) {
    const char* rawArgv0 = (argc > 0 && argv != nullptr) ? argv[0] : nullptr;
    std::string selfNroPath = Network::Updater::resolveExecutablePath(rawArgv0);

    // Inicializa subsistemas básicos com RAII estrito e limpa artefatos órfãos do updater
    Utils::Logger::init();
    Utils::TitleResolver::instance();
    Utils::Logger::log("MAIN", "Iniciando Google Drive Cloud Save Suite (gdrive-sync)");
    Network::Updater::cleanupOrphanArtifacts(selfNroPath);

#ifdef __SWITCH__
    // Monta RomFS embutido no .nro (garante acesso a romfs:/cacert.pem para TLS estrito)
    Result romfsRc = romfsInit();
    if (R_FAILED(romfsRc)) {
        Utils::Logger::log("MAIN", "Aviso: romfsInit() falhou; TLS dependerá de cacert.pem no cartão SD.");
    }
    auto romfsGuard = Core::makeScopeGuard([romfsRc]() {
        if (R_SUCCEEDED(romfsRc)) romfsExit();
    });

    // Serviços de idioma do sistema e rede (essenciais para NACP e DNS/libcurl)
    Result setRc = setInitialize();
    auto setGuard = Core::makeScopeGuard([setRc]() {
        if (R_SUCCEEDED(setRc)) setExit();
    });

    Result nifmRc = nifmInitialize(NifmServiceType_User);
    auto nifmGuard = Core::makeScopeGuard([nifmRc]() {
        if (R_SUCCEEDED(nifmRc)) nifmExit();
    });

    // Rede via sockets para libcurl/mbedTLS
    Result sockRc = socketInitializeDefault();
    if (R_FAILED(sockRc)) {
        Utils::Logger::log("MAIN", "Falha ao inicializar socket libnx");
    }
    auto sockGuard = Core::makeScopeGuard([sockRc]() {
        if (R_SUCCEEDED(sockRc)) socketExit();
    });

    // Configuração de entrada dos controles (Pad) e tela sensível ao toque
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    hidInitializeTouchScreen();
#endif

    {
        // Instanciação das camadas arquiteturais
        Core::StateMachine stateMachine;
        Network::DriveClient driveClient;
        bool cliForce = false;
        bool cliDryRun = false;
        for (int i = 1; i < argc; ++i) {
            if (argv && argv[i]) {
                if (std::strcmp(argv[i], "--force") == 0) {
                    cliForce = true;
                } else if (std::strcmp(argv[i], "--dry-run") == 0) {
                    cliDryRun = true;
                }
            }
        }
        if (cliForce) {
            driveClient.setForceUploadEnabled(true);
            Utils::Logger::log("MAIN", "Modo --force habilitado: trava de queda de tamanho ignorada mediante confirmação.");
        }
        if (cliDryRun) {
            driveClient.setDryRunEnabled(true);
            Utils::Logger::log("MAIN", "Modo --dry-run habilitado: nenhuma remoção será executada na política de retenção.");
        }
        Storage::SaveManager saveManager;
        Core::SyncEngine syncEngine(driveClient, saveManager, stateMachine);
        Network::Updater updater(selfNroPath);
        UI::UIManager uiManager(stateMachine, syncEngine, driveClient, saveManager, updater);

        if (!uiManager.init()) {
            Utils::Logger::log("MAIN", "Falha crítica ao inicializar renderizador gráfico.");
            return 1;
        }

        Utils::Logger::log("MAIN", "Loop principal iniciado a 60 FPS contínuos (Controles + Touch).");

        // Loop de eventos Horizon OS (Garantia Anti-Congelamento)
#ifdef __SWITCH__
        int frameCount = 0;
        bool wasTouching = false;
        int lastTouchX = 0;
        int lastTouchY = 0;

        while (appletMainLoop()) {
            const u64 frameStart = armGetSystemTick();
            frameCount++;
            padUpdate(&pad);
            u64 kDown = padGetButtonsDown(&pad);

            // Debounce do botão (+): ignora eventuais transições no carregamento do hbmenu
            if (frameCount > 15 && (kDown & HidNpadButton_Plus)) {
                Utils::Logger::log("MAIN", "Saída solicitada pelo botão (+).");
                break;
            }

            // Leitura da tela sensível ao toque (dispara ao soltar o dedo para evitar duplo-toque)
            UI::TouchEvent touchEvent{};
            HidTouchScreenState touchState{};
            if (hidGetTouchScreenStates(&touchState, 1) && touchState.count > 0) {
                int rawX = static_cast<int>(touchState.touches[0].x);
                int rawY = static_cast<int>(touchState.touches[0].y);
                int dispW = static_cast<int>(uiManager.getDisplayWidth());
                int dispH = static_cast<int>(uiManager.getDisplayHeight());
                lastTouchX = (rawX * dispW) / 1280;
                lastTouchY = (rawY * dispH) / 720;
                wasTouching = true;
            } else if (wasTouching) {
                wasTouching = false;
                if (frameCount > 15) {
                    touchEvent.tapped = true;
                    touchEvent.x = lastTouchX;
                    touchEvent.y = lastTouchY;
                }
            }

            uiManager.handleInput(kDown);
            if (touchEvent.tapped) {
                if (uiManager.handleTouch(touchEvent)) {
                    Utils::Logger::log("MAIN", "Saída solicitada via toque no botão (+).");
                    break;
                }
            }

            uiManager.update();
            if (uiManager.shouldExitForReload()) {
                Utils::Logger::log("MAIN", "Reiniciando aplicativo para nova versão via envSetNextLoad.");
                break;
            }
            uiManager.render();

            // render() já espera o vsync. A pausa só entra se o quadro não esperou (ex.: sem framebuffer),
            // para não ocupar um núcleo inteiro à toa.
            const u64 spentNs = armTicksToNs(armGetSystemTick() - frameStart);
            if (spentNs < 4'000'000ULL) svcSleepThread(static_cast<s64>(16'000'000ULL - spentNs));
        }

        char endBuf[64];
        std::snprintf(endBuf, sizeof(endBuf), "Loop principal concluído após %d frames.", frameCount);
        Utils::Logger::log("MAIN", endBuf);
#else
        // Mock loop de teste de desktop
        for (int frame = 0; frame < 5; ++frame) {
            uiManager.update();
            if (uiManager.shouldExitForReload()) {
                Utils::Logger::log("MAIN", "Reiniciando aplicativo para nova versão via envSetNextLoad.");
                break;
            }
            uiManager.render();
        }
#endif

        Utils::Logger::log("MAIN", "Encerrando aplicação de forma graciosa.");
    }

    return 0;
}
