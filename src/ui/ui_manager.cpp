#include "ui_manager.hpp"
#include "../utils/time_util.hpp"
#include <algorithm>
#include <cstdio>

namespace UI {

    UIManager::UIManager(
        Core::StateMachine& stateMachine,
        Core::SyncEngine& syncEngine,
        Network::DriveClient& driveClient,
        Storage::SaveManager& saveManager
    ) : m_stateMachine(stateMachine),
        m_engine(syncEngine),
        m_client(driveClient),
        m_saveManager(saveManager),
        m_oauth(driveClient),
        m_display(),
        m_textures(),
        m_screenMain(m_display, m_textures, syncEngine, driveClient, saveManager),
        m_screenSelect(m_display, m_textures, saveManager, driveClient),
        m_screenRestore(m_display, m_textures, saveManager, driveClient),
        m_settingsOption(0),
        m_settingsFooterHitCount(0) {}

    UIManager::~UIManager() {
        cleanup();
    }

    bool UIManager::init() {
        if (!m_display.init()) return false;
        m_textures.init();
        m_screenMain.refreshSummary();
        return true;
    }

    void UIManager::cleanup() {
        m_textures.cleanup();
        m_display.cleanup();
    }

    void UIManager::activateMainCard(int sel) {
        if (sel == 0) {
            m_engine.startFullBackup();
        } else if (sel == 1) {
            m_screenRestore.setPreferredTitleId(0);
            m_screenRestore.refreshAsync();
            m_stateMachine.setScreen(Core::Screen::RESTORE_SELECT);
        } else if (sel == 2) {
            m_screenSelect.refreshGames();
            m_stateMachine.setScreen(Core::Screen::GAME_SELECT);
        } else if (sel == 3) {
            m_oauth.startDeviceAuth();
            m_stateMachine.setScreen(Core::Screen::OAUTH_MODAL);
        }
    }

    void UIManager::activateSettingsOption(int option) {
        if (option == 0) {
            m_engine.startTestConnection();
        } else if (option == 1) {
            m_oauth.startDeviceAuth();
            m_stateMachine.setScreen(Core::Screen::OAUTH_MODAL);
        }
    }

    void UIManager::handleInput(u64 kDown) {
        Core::Screen curScreen = m_stateMachine.getScreen();

        if (curScreen == Core::Screen::MAIN) {
            m_screenMain.handleInput(kDown);
#ifdef __SWITCH__
            if (kDown & HidNpadButton_A) {
                activateMainCard(m_screenMain.getSelectedIndex());
            } else if (kDown & HidNpadButton_Y) {
                activateMainCard(3);
            } else if (kDown & HidNpadButton_Minus) {
                m_settingsOption = 0;
                m_stateMachine.setScreen(Core::Screen::SETTINGS);
            } else if (kDown & HidNpadButton_X) {
                m_stateMachine.setScreen(Core::Screen::HELP_MODAL);
            }
#endif
        } else if (curScreen == Core::Screen::GAME_SELECT) {
            m_screenSelect.handleInput(kDown);
#ifdef __SWITCH__
            if (kDown & HidNpadButton_B) {
                m_screenMain.refreshSummary();
                m_stateMachine.setScreen(Core::Screen::MAIN);
            } else if (kDown & HidNpadButton_A) {
                u64 tid = m_screenSelect.getSelectedTitleId();
                if (tid != 0) {
                    m_engine.startSingleBackup(tid, m_textures.getTitleName(tid));
                }
            } else if (kDown & HidNpadButton_X) {
                u64 tid = m_screenSelect.getSelectedTitleId();
                m_screenRestore.setPreferredTitleId(tid);
                m_screenRestore.refreshAsync();
                m_stateMachine.setScreen(Core::Screen::RESTORE_SELECT);
            }
#endif
        } else if (curScreen == Core::Screen::RESTORE_SELECT) {
            m_screenRestore.handleInput(kDown);
#ifdef __SWITCH__
            if (kDown & HidNpadButton_B) {
                m_screenMain.refreshSummary();
                m_stateMachine.setScreen(Core::Screen::MAIN);
            } else if (kDown & HidNpadButton_A) {
                if (!m_screenRestore.isLoading() && m_screenRestore.hasSelectedCandidate()) {
                    auto cand = m_screenRestore.getSelectedCandidate();
                    m_engine.startSingleRestore(cand.driveFile, m_textures.getTitleName(cand.driveFile.titleId));
                }
            } else if (kDown & HidNpadButton_Y) {
                m_engine.startFullRestore();
            } else if (kDown & HidNpadButton_X) {
                m_screenRestore.refreshAsync();
            }
#endif
        } else if (curScreen == Core::Screen::SETTINGS) {
#ifdef __SWITCH__
            if (kDown & (HidNpadButton_Down | HidNpadButton_StickLDown)) {
                m_settingsOption = (m_settingsOption + 1) % 2;
            } else if (kDown & (HidNpadButton_Up | HidNpadButton_StickLUp)) {
                m_settingsOption = (m_settingsOption + 1) % 2;
            } else if ((kDown & HidNpadButton_B) || (kDown & HidNpadButton_Minus)) {
                m_screenMain.refreshSummary();
                m_stateMachine.setScreen(Core::Screen::MAIN);
            } else if (kDown & HidNpadButton_A) {
                activateSettingsOption(m_settingsOption);
            }
#endif
        } else if (curScreen == Core::Screen::HELP_MODAL) {
#ifdef __SWITCH__
            if ((kDown & HidNpadButton_B) || (kDown & HidNpadButton_A)) {
                m_stateMachine.setScreen(Core::Screen::MAIN);
            }
#endif
        } else if (curScreen == Core::Screen::OAUTH_MODAL) {
#ifdef __SWITCH__
            if (kDown & HidNpadButton_B) {
                m_oauth.cancelAuth();
                m_screenMain.refreshSummary();
                m_stateMachine.setScreen(Core::Screen::MAIN);
            } else if (kDown & HidNpadButton_X) {
                m_oauth.startDeviceAuth();
            }
#endif
        } else if (curScreen == Core::Screen::OPERATION_PROGRESS) {
#ifdef __SWITCH__
            if (m_engine.isRunning()) {
                if (kDown & HidNpadButton_B) {
                    m_engine.requestCancel();
                }
            } else {
                if ((kDown & HidNpadButton_A) || (kDown & HidNpadButton_B)) {
                    m_screenMain.refreshSummary();
                    m_stateMachine.setScreen(Core::Screen::MAIN);
                }
            }
#endif
        }
    }

    bool UIManager::handleTouch(const TouchEvent& touch) {
        if (!touch.tapped) return false;

        Core::Screen curScreen = m_stateMachine.getScreen();
        int dispW = static_cast<int>(m_display.getWidth());
        int dispH = static_cast<int>(m_display.getHeight());

        if (curScreen == Core::Screen::MAIN) {
            auto act = m_screenMain.handleTouch(touch);
            if (act == MainTouchAction::ACTIVATE_CARD) {
                activateMainCard(m_screenMain.getSelectedIndex());
            } else if (act == MainTouchAction::OPEN_HELP) {
                m_stateMachine.setScreen(Core::Screen::HELP_MODAL);
            } else if (act == MainTouchAction::OPEN_SETTINGS) {
                m_settingsOption = 0;
                m_stateMachine.setScreen(Core::Screen::SETTINGS);
            } else if (act == MainTouchAction::OPEN_OAUTH) {
                activateMainCard(3);
            } else if (act == MainTouchAction::EXIT_APP) {
                return true;
            }
        } else if (curScreen == Core::Screen::GAME_SELECT) {
            auto act = m_screenSelect.handleTouch(touch);
            if (act == SelectTouchAction::BACK) {
                m_screenMain.refreshSummary();
                m_stateMachine.setScreen(Core::Screen::MAIN);
            } else if (act == SelectTouchAction::OPEN_HISTORY) {
                u64 tid = m_screenSelect.getSelectedTitleId();
                m_screenRestore.setPreferredTitleId(tid);
                m_screenRestore.refreshAsync();
                m_stateMachine.setScreen(Core::Screen::RESTORE_SELECT);
            } else if (act == SelectTouchAction::SYNC_SELECTED) {
                u64 tid = m_screenSelect.getSelectedTitleId();
                if (tid != 0) {
                    m_engine.startSingleBackup(tid, m_textures.getTitleName(tid));
                }
            }
        } else if (curScreen == Core::Screen::RESTORE_SELECT) {
            auto act = m_screenRestore.handleTouch(touch);
            if (act == RestoreTouchAction::BACK) {
                m_screenMain.refreshSummary();
                m_stateMachine.setScreen(Core::Screen::MAIN);
            } else if (act == RestoreTouchAction::REFRESH) {
                m_screenRestore.refreshAsync();
            } else if (act == RestoreTouchAction::RESTORE_ALL) {
                m_engine.startFullRestore();
            } else if (act == RestoreTouchAction::RESTORE_SELECTED) {
                if (!m_screenRestore.isLoading() && m_screenRestore.hasSelectedCandidate()) {
                    auto cand = m_screenRestore.getSelectedCandidate();
                    m_engine.startSingleRestore(cand.driveFile, m_textures.getTitleName(cand.driveFile.titleId));
                }
            }
        } else if (curScreen == Core::Screen::SETTINGS) {
            for (size_t i = 0; i < m_settingsFooterHitCount; ++i) {
                if (m_settingsFooterHits[i].bounds.contains(touch.x, touch.y)) {
                    if (m_settingsFooterHits[i].actionId == 0) {
                        m_screenMain.refreshSummary();
                        m_stateMachine.setScreen(Core::Screen::MAIN);
                    } else if (m_settingsFooterHits[i].actionId == 1) {
                        activateSettingsOption(m_settingsOption);
                    }
                    return false;
                }
            }

            int marginX = m_display.s(30);
            int leftW = m_display.s(640);
            int actionStartY = m_display.s(344);
            int btnH = m_display.s(82);
            int btnGap = m_display.s(14);

            Rect btn0{marginX, actionStartY, leftW, btnH};
            Rect btn1{marginX, actionStartY + btnH + btnGap, leftW, btnH};
            if (btn0.contains(touch.x, touch.y)) {
                m_settingsOption = 0;
                activateSettingsOption(0);
            } else if (btn1.contains(touch.x, touch.y)) {
                m_settingsOption = 1;
                activateSettingsOption(1);
            }
        } else if (curScreen == Core::Screen::OAUTH_MODAL) {
            int modalW = m_display.s(700);
            int modalH = m_display.s(420);
            int modalX = (dispW - modalW) / 2;
            int modalY = (dispH - modalH) / 2;
            Rect modalRect{modalX, modalY, modalW, modalH};
            if (!modalRect.contains(touch.x, touch.y)) {
                m_oauth.cancelAuth();
                m_screenMain.refreshSummary();
                m_stateMachine.setScreen(Core::Screen::MAIN);
            } else if (touch.y >= modalY + modalH - m_display.s(56)) {
                if (touch.x < modalX + modalW - m_display.s(200)) {
                    m_oauth.startDeviceAuth();
                } else {
                    m_oauth.cancelAuth();
                    m_screenMain.refreshSummary();
                    m_stateMachine.setScreen(Core::Screen::MAIN);
                }
            }
        } else if (curScreen == Core::Screen::HELP_MODAL) {
            int modalW = m_display.s(880);
            int modalH = m_display.s(520);
            int modalX = (dispW - modalW) / 2;
            int modalY = (dispH - modalH) / 2;
            Rect modalRect{modalX, modalY, modalW, modalH};
            if (!modalRect.contains(touch.x, touch.y) || touch.y >= modalY + modalH - m_display.s(56)) {
                m_stateMachine.setScreen(Core::Screen::MAIN);
            }
        } else if (curScreen == Core::Screen::OPERATION_PROGRESS) {
            int modalH = m_display.s(410);
            int modalY = (dispH - modalH) / 2;
            if (m_engine.isRunning()) {
                if (touch.y >= modalY + modalH - m_display.s(56)) {
                    m_engine.requestCancel();
                }
            } else {
                m_screenMain.refreshSummary();
                m_stateMachine.setScreen(Core::Screen::MAIN);
            }
        }

        return false;
    }

    void UIManager::update() {
        m_engine.poll();
        m_screenRestore.poll();

        if (m_stateMachine.getScreen() == Core::Screen::OAUTH_MODAL) {
            auto status = m_oauth.pollAuthStatus();
            if (status == Network::OAuthState::AUTHORIZED) {
                m_screenMain.refreshSummary();
                m_stateMachine.setScreen(Core::Screen::MAIN);
            }
        }
    }

    void UIManager::renderSettingsScreen() {
        int dispW = static_cast<int>(m_display.getWidth());
        int dispH = static_cast<int>(m_display.getHeight());
        int marginX = m_display.s(30);
        int headerH = m_display.s(64);
        int footerH = m_display.s(56);

        m_display.drawRect(0, 0, dispW, dispH, Colors::CANVAS_BG);

        // Cabeçalho Horizon OS
        m_display.drawRoundedRect(marginX, m_display.s(17), m_display.s(4), m_display.s(30), m_display.s(2), Colors::CYAN_BASE);
        m_display.drawText(marginX + m_display.s(14), m_display.s(18), "Configurações", m_display.s(24), Colors::TEXT_PRIMARY);
        std::string_view subHdr = "Conta Google & Diagnóstico do Sistema";
        int subH = m_display.s(16);
        int subW = m_display.getFont().measureTextWidth(subHdr, subH);
        m_display.drawText(dispW - m_display.s(36) - subW, m_display.s(23), subHdr, subH, Colors::TEXT_MUTED);
        m_display.drawRect(marginX, headerH - m_display.sMin1(1), dispW - 2 * marginX, m_display.sMin1(1), Colors::DIVIDER);

        int topY = m_display.s(82);
        int contentH = dispH - topY - footerH - m_display.s(18);
        int leftW = m_display.s(640);
        int gapX = m_display.s(22);
        int rightX = marginX + leftW + gapX;
        int rightW = dispW - rightX - marginX;
        int radius = m_display.s(10);

        // Coluna Esquerda: Resumo da Conta + 2 Ações interativas
        int infoH = m_display.s(242);
        m_display.drawRoundedRect(marginX, topY, leftW, infoH, radius, Colors::PANEL_BG);
        m_display.drawRoundedRectOutline(marginX, topY, leftW, infoH, radius, m_display.sMin1(1), Colors::DIVIDER);

        int padX = m_display.s(24);
        int infoInnerW = leftW - 2 * padX;
        int iy = topY + m_display.s(18);
        m_display.drawText(marginX + padX, iy, "Conta & Armazenamento", m_display.s(17), Colors::TEXT_PRIMARY);
        iy += m_display.s(30);
        m_display.drawRect(marginX + padX, iy, infoInnerW, m_display.sMin1(1), Colors::DIVIDER);
        iy += m_display.s(16);

        auto drawSettingInfo = [&](std::string_view label, std::string_view value, u32 col) {
            m_display.drawText(marginX + padX, iy, label, m_display.s(13), Colors::TEXT_MUTED);
            iy += m_display.s(19);
            m_display.drawTextTruncated(marginX + padX, iy, value, m_display.s(16), infoInnerW, col);
            iy += m_display.s(38);
        };

        const std::string& folderName = m_client.getFolderName();
        drawSettingInfo("Pasta de Destino no Google Drive", folderName.empty() ? "Switch Saves" : folderName, Colors::CYAN_BASE);

        const std::string& cid = m_client.getClientId();
        std::string shortCid = cid.empty() ? "Não configurado" : (cid.size() > 28 ? (cid.substr(0, 28) + "...") : cid);
        drawSettingInfo("OAuth Client ID", shortCid, Colors::TEXT_SECONDARY);

        bool configured = m_client.isConfigured();
        drawSettingInfo("Status da Autenticação", configured ? "Conta Google vinculada (Refresh Token ativo)" : "Aguardando vinculação OAuth 2.0", configured ? Colors::SUCCESS_TEXT : Colors::WARNING);

        // Botões interativos na esquerda
        int actionStartY = topY + infoH + m_display.s(20);
        int btnH = m_display.s(82);
        int btnGap = m_display.s(14);

        auto drawSettingAction = [&](int idx, int y, std::string_view title, std::string_view sub) {
            bool focused = (m_settingsOption == idx);
            u32 bg = focused ? Colors::CARD_FOCUS : Colors::CARD_IDLE;
            m_display.drawRoundedRect(marginX, y, leftW, btnH, radius, bg);
            m_display.drawRoundedRectOutline(marginX, y, leftW, btnH, radius, m_display.sMin1(1), Colors::DIVIDER);

            int textW = leftW - 2 * padX;
            m_display.drawTextTruncated(marginX + padX, y + m_display.s(16), title, m_display.s(18), textW, Colors::TEXT_PRIMARY);
            m_display.drawTextTruncated(marginX + padX, y + m_display.s(46), sub, m_display.s(14), textW, Colors::TEXT_SECONDARY);

            if (focused) {
                m_display.drawFocusBorder(marginX, y, leftW, btnH, radius);
            }
        };

        drawSettingAction(0, actionStartY, "Testar Conexão e Permissões da API", "Valida token OAuth 2.0, rede TLS e acesso à pasta no Drive");
        drawSettingAction(1, actionStartY + btnH + btnGap, configured ? "Re-vincular / Trocar Conta Google" : "Vincular Conta Google", "Iniciar pareamento via código de dispositivo em google.com/device");

        // Coluna Direita: Diagnóstico / Sistema
        m_display.drawRoundedRect(rightX, topY, rightW, contentH, radius, Colors::PANEL_BG);
        m_display.drawRoundedRectOutline(rightX, topY, rightW, contentH, radius, m_display.sMin1(1), Colors::DIVIDER);

        int rPad = m_display.s(24);
        int rInnerW = rightW - 2 * rPad;
        int dy = topY + m_display.s(18);
        m_display.drawText(rightX + rPad, dy, "Diagnóstico do Sistema", m_display.s(17), Colors::TEXT_PRIMARY);
        dy += m_display.s(30);
        m_display.drawRect(rightX + rPad, dy, rInnerW, m_display.sMin1(1), Colors::DIVIDER);
        dy += m_display.s(18);

        auto drawDiagRow = [&](std::string_view label, std::string_view val, u32 col) {
            m_display.drawText(rightX + rPad, dy, label, m_display.s(13), Colors::TEXT_MUTED);
            dy += m_display.s(20);
            m_display.drawTextTruncated(rightX + rPad, dy, val, m_display.s(16), rInnerW, col);
            dy += m_display.s(46);
        };

        std::string_view resStr = m_display.isDocked() ? "1080p Dock (1920x1080)" : "720p Portátil (1280x720)";
        drawDiagRow("Resolução de Vídeo Atual", resStr, Colors::CYAN_BASE);

        bool rtcSane = Utils::TimeUtil::isTimestampSane(Utils::TimeUtil::getNowUtc());
        drawDiagRow(
            "Trava Temporal RTC",
            rtcSane ? "Ativa (Relógio sincronizado)" : "Bloqueio preventivo (Relógio < 2025)",
            rtcSane ? Colors::SUCCESS_TEXT : Colors::WARNING
        );

        drawDiagRow("Integridade de Dados", "Verificação CRC32 & Rollback transacional", Colors::TEXT_SECONDARY);
        drawDiagRow("Estrutura na Nuvem", "PKZIP + Lockstep (Raiz + Snapshots)", Colors::TEXT_SECONDARY);
        drawDiagRow("Versão do Software", "v0.1.1", Colors::TEXT_PRIMARY);

        static constexpr FooterPrompt kPrompts[] = {
            {"B", "Voltar", 0},
            {"A", "Selecionar", 1}
        };
        m_settingsFooterHitCount = sizeof(kPrompts) / sizeof(kPrompts[0]);
        m_display.renderFooterBar(kPrompts, m_settingsFooterHitCount, m_settingsFooterHits.data(), m_settingsFooterHits.size());
    }

    void UIManager::renderOAuthModal() {
        m_display.drawRect(0, 0, static_cast<int>(m_display.getWidth()), static_cast<int>(m_display.getHeight()), Colors::MODAL_BACKDROP);

        int modalW = m_display.s(700);
        int modalH = m_display.s(420);
        int modalX = (static_cast<int>(m_display.getWidth()) - modalW) / 2;
        int modalY = (static_cast<int>(m_display.getHeight()) - modalH) / 2;
        int radius = m_display.s(12);
        int padX = m_display.s(32);
        int innerW = modalW - 2 * padX;

        m_display.drawRoundedRect(modalX, modalY, modalW, modalH, radius, Colors::MODAL_BG);
        m_display.drawRoundedRectOutline(modalX, modalY, modalW, modalH, radius, m_display.sMin1(1), Colors::DIVIDER);

        m_display.drawGoogleDriveIcon(modalX + padX + m_display.s(12), modalY + m_display.s(32), m_display.s(24));
        m_display.drawText(modalX + padX + m_display.s(34), modalY + m_display.s(20), "Vincular Conta Google", m_display.s(22), Colors::TEXT_PRIMARY);
        m_display.drawRect(modalX + padX, modalY + m_display.s(64), innerW, m_display.sMin1(1), Colors::DIVIDER);

        int footerLineY = modalY + modalH - m_display.s(56);
        int footerCenterY = modalY + modalH - m_display.s(28);
        int promptH = m_display.s(16);
        int glyphR = m_display.s(10);

        auto drawModalRightPrompt = [&](int rightAnchorX, std::string_view btn, std::string_view label, u32 lblColor) -> int {
            int btnFontH = std::max(10, (glyphR * 12) / 10);
            int gw = std::max(glyphR * 2, m_display.getFont().measureTextWidth(btn, btnFontH) + glyphR);
            int lw = m_display.getFont().measureTextWidth(label, promptH);
            int gap = m_display.s(8);
            int total = gw + gap + lw;
            int startX = rightAnchorX - total;
            m_display.drawButtonGlyph(startX, footerCenterY, btn, glyphR);
            m_display.drawText(startX + gw + gap, footerCenterY - promptH / 2 - m_display.sMin1(1), label, promptH, lblColor);
            return startX - m_display.s(24);
        };

        if (m_oauth.getState() == Network::OAuthState::FAILED) {
            m_display.drawText(modalX + padX, modalY + m_display.s(88), "Não foi possível iniciar o pareamento OAuth 2.0:", m_display.s(17), Colors::ERROR);

            std::string errMsg = m_oauth.getErrorMessage();
            if (errMsg.empty()) errMsg = "Erro desconhecido ao contatar oauth2.googleapis.com";
            int boxY = modalY + m_display.s(124);
            int boxH = m_display.s(74);
            m_display.drawRoundedRect(modalX + padX, boxY, innerW, boxH, m_display.s(8), Colors::PANEL_BG);
            m_display.drawRoundedRectOutline(modalX + padX, boxY, innerW, boxH, m_display.s(8), m_display.sMin1(1), Colors::DIVIDER);
            m_display.drawTextTruncated(modalX + padX + m_display.s(16), boxY + m_display.s(26), errMsg, m_display.s(15), innerW - m_display.s(32), Colors::WARNING);

            m_display.drawText(modalX + padX, modalY + m_display.s(220), "Verifique:", m_display.s(15), Colors::TEXT_PRIMARY);
            m_display.drawTextTruncated(modalX + padX + m_display.s(8), modalY + m_display.s(248), "• Arquivo sdmc:/config/gdrive-sync/config.json possui client_id válido", m_display.s(14), innerW, Colors::TEXT_SECONDARY);
            m_display.drawTextTruncated(modalX + padX + m_display.s(8), modalY + m_display.s(272), "• Conexão Wi-Fi ativa e relógio do Switch ajustado", m_display.s(14), innerW, Colors::TEXT_SECONDARY);
            m_display.drawTextTruncated(modalX + padX + m_display.s(8), modalY + m_display.s(296), "• Client ID do tipo TVs e dispositivos de entrada limitada", m_display.s(14), innerW, Colors::TEXT_SECONDARY);

            m_display.drawRect(modalX + padX, footerLineY, innerW, m_display.sMin1(1), Colors::DIVIDER);
            int nextX = drawModalRightPrompt(modalX + modalW - padX, "B", "Fechar", Colors::TEXT_PRIMARY);
            drawModalRightPrompt(nextX, "X", "Tentar Novamente", Colors::CYAN_BASE);
            return;
        }

        m_display.drawText(modalX + padX, modalY + m_display.s(88), "1. No celular ou computador, acesse o endereço abaixo:", m_display.s(16), Colors::TEXT_SECONDARY);
        m_display.drawTextTruncated(modalX + padX, modalY + m_display.s(116), m_oauth.getVerificationUrl(), m_display.s(20), innerW, Colors::CYAN_BASE);

        m_display.drawText(modalX + padX, modalY + m_display.s(160), "2. Digite o código de ativação exibido abaixo:", m_display.s(16), Colors::TEXT_SECONDARY);

        int codeBoxY = modalY + m_display.s(192);
        int codeBoxH = m_display.s(76);
        m_display.drawRoundedRect(modalX + padX, codeBoxY, innerW, codeBoxH, m_display.s(10), Colors::PANEL_BG);
        m_display.drawRoundedRectOutline(modalX + padX, codeBoxY, innerW, codeBoxH, m_display.s(10), m_display.sMin1(1), Colors::DIVIDER);

        std::string code = m_oauth.getUserCode();
        if (code.empty()) code = "GERANDO...";
        int codeH = m_display.s(32);
        int codeW = m_display.getFont().measureTextWidth(code, codeH);
        int codeX = modalX + (modalW - codeW) / 2;
        m_display.drawText(codeX, codeBoxY + (codeBoxH - codeH) / 2 - m_display.sMin1(2), code, codeH, Colors::WARNING);

        m_display.drawText(modalX + padX, modalY + m_display.s(292), "Aguardando confirmação remota da conta no navegador...", m_display.s(14), Colors::TEXT_MUTED);

        m_display.drawRect(modalX + padX, footerLineY, innerW, m_display.sMin1(1), Colors::DIVIDER);
        int nextX = drawModalRightPrompt(modalX + modalW - padX, "B", "Cancelar", Colors::TEXT_PRIMARY);
        drawModalRightPrompt(nextX, "X", "Novo Código", Colors::TEXT_SECONDARY);
    }

    void UIManager::renderOperationModal() {
        m_display.drawRect(0, 0, static_cast<int>(m_display.getWidth()), static_cast<int>(m_display.getHeight()), Colors::MODAL_BACKDROP);

        int modalW = m_display.s(740);
        int modalH = m_display.s(410);
        int modalX = (static_cast<int>(m_display.getWidth()) - modalW) / 2;
        int modalY = (static_cast<int>(m_display.getHeight()) - modalH) / 2;
        int radius = m_display.s(12);
        int padX = m_display.s(32);
        int innerW = modalW - 2 * padX;

        m_display.drawRoundedRect(modalX, modalY, modalW, modalH, radius, Colors::MODAL_BG);
        m_display.drawRoundedRectOutline(modalX, modalY, modalW, modalH, radius, m_display.sMin1(1), Colors::DIVIDER);

        int footerLineY = modalY + modalH - m_display.s(56);
        int footerCenterY = modalY + modalH - m_display.s(28);
        int promptH = m_display.s(16);
        int glyphR = m_display.s(10);

        auto drawModalFooterBtn = [&](std::string_view btn, std::string_view label, u32 lblCol) {
            int btnFontH = std::max(10, (glyphR * 12) / 10);
            int gw = std::max(glyphR * 2, m_display.getFont().measureTextWidth(btn, btnFontH) + glyphR);
            int lw = m_display.getFont().measureTextWidth(label, promptH);
            int gap = m_display.s(8);
            int startX = (modalX + modalW - padX) - (gw + gap + lw);
            m_display.drawButtonGlyph(startX, footerCenterY, btn, glyphR);
            m_display.drawText(startX + gw + gap, footerCenterY - promptH / 2 - m_display.sMin1(1), label, promptH, lblCol);
        };

        bool running = m_engine.isRunning();
        if (running) {
            m_display.drawText(modalX + padX, modalY + m_display.s(20), "Sincronização em Andamento", m_display.s(22), Colors::TEXT_PRIMARY);
            m_display.drawRect(modalX + padX, modalY + m_display.s(64), innerW, m_display.sMin1(1), Colors::DIVIDER);

            m_display.drawTextTruncated(modalX + padX, modalY + m_display.s(92), m_engine.getCurrentGame(), m_display.s(20), innerW, Colors::CYAN_BASE);
            m_display.drawTextTruncated(modalX + padX, modalY + m_display.s(128), m_engine.getStatusDetail(), m_display.s(16), innerW, Colors::TEXT_SECONDARY);

            int barX = modalX + padX;
            int barY = modalY + m_display.s(186);
            int barW = innerW;
            int barH = m_display.s(16);
            int barR = m_display.s(6);

            m_display.drawRoundedRect(barX, barY, barW, barH, barR, Colors::PANEL_BG);
            m_display.drawRoundedRectOutline(barX, barY, barW, barH, barR, m_display.sMin1(1), Colors::DIVIDER);
            float p = std::clamp(m_engine.getProgress(), 0.0f, 1.0f);
            int fillW = static_cast<int>(static_cast<float>(barW) * p);
            if (fillW > 0) {
                m_display.drawRoundedRect(barX, barY, std::max(barH, fillW), barH, barR, Colors::CYAN_BASE);
            }

            char pctBuf[16];
            std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", static_cast<int>(p * 100.0f));
            int pctH = m_display.s(15);
            int pctW = m_display.getFont().measureTextWidth(pctBuf, pctH);
            m_display.drawText(barX + barW - pctW, barY + m_display.s(26), pctBuf, pctH, Colors::TEXT_SECONDARY);

            m_display.drawRect(modalX + padX, footerLineY, innerW, m_display.sMin1(1), Colors::DIVIDER);
            drawModalFooterBtn("B", "Cancelar Operação", Colors::TEXT_PRIMARY);
        } else {
            auto summary = m_engine.getSummary();
            std::string title = summary.success ? "Operação Concluída com Sucesso!" : "Operação Concluída com Avisos";
            u32 titleColor = summary.success ? Colors::SUCCESS_TEXT : Colors::WARNING;
            m_display.drawTextTruncated(modalX + padX, modalY + m_display.s(20), title, m_display.s(22), innerW, titleColor);
            m_display.drawRect(modalX + padX, modalY + m_display.s(64), innerW, m_display.sMin1(1), Colors::DIVIDER);

            int statY = modalY + m_display.s(88);
            m_display.drawText(modalX + padX, statY, "Resumo da Operação:", m_display.s(16), Colors::WARNING);
            statY += m_display.s(30);

            char sBuf[128];
            std::snprintf(sBuf, sizeof(sBuf), "• Concluídos com sucesso: %d", summary.successCount);
            m_display.drawTextTruncated(modalX + padX + m_display.s(12), statY, sBuf, m_display.s(16), innerW - m_display.s(12), Colors::SUCCESS_TEXT);
            statY += m_display.s(28);

            std::snprintf(sBuf, sizeof(sBuf), "• Falhas ou erros: %d", summary.failCount);
            m_display.drawTextTruncated(modalX + padX + m_display.s(12), statY, sBuf, m_display.s(16), innerW - m_display.s(12), summary.failCount == 0 ? Colors::TEXT_SECONDARY : Colors::ERROR);
            statY += m_display.s(28);

            if (!summary.logMessages.empty()) {
                m_display.drawTextTruncated(modalX + padX + m_display.s(12), statY, "• " + summary.logMessages.back(), m_display.s(15), innerW - m_display.s(12), Colors::ACTION_CLOUD);
                statY += m_display.s(28);
            }

            // Bloco técnico consolidado no resumo pós-operação
            int techBoxY = std::max(statY + m_display.s(10), footerLineY - m_display.s(76));
            int techBoxH = m_display.s(56);
            m_display.drawRoundedRect(modalX + padX, techBoxY, innerW, techBoxH, m_display.s(8), Colors::PANEL_BG);
            m_display.drawRoundedRectOutline(modalX + padX, techBoxY, innerW, techBoxH, m_display.s(8), m_display.sMin1(1), Colors::DIVIDER);
            m_display.drawTextTruncated(
                modalX + padX + m_display.s(16),
                techBoxY + m_display.s(19),
                "Integridade verificada via Checksum CRC32, trava RTC e backup preventivo em SDMC.",
                m_display.s(14),
                innerW - m_display.s(32),
                Colors::TEXT_MUTED
            );

            m_display.drawRect(modalX + padX, footerLineY, innerW, m_display.sMin1(1), Colors::DIVIDER);
            drawModalFooterBtn("A", "Continuar", Colors::TEXT_PRIMARY);
        }
    }

    void UIManager::renderHelpModal() {
        m_display.drawRect(0, 0, static_cast<int>(m_display.getWidth()), static_cast<int>(m_display.getHeight()), Colors::MODAL_BACKDROP);

        int modalW = m_display.s(880);
        int modalH = m_display.s(520);
        int modalX = (static_cast<int>(m_display.getWidth()) - modalW) / 2;
        int modalY = (static_cast<int>(m_display.getHeight()) - modalH) / 2;
        int radius = m_display.s(12);
        int padX = m_display.s(32);
        int innerW = modalW - 2 * padX;

        m_display.drawRoundedRect(modalX, modalY, modalW, modalH, radius, Colors::MODAL_BG);
        m_display.drawRoundedRectOutline(modalX, modalY, modalW, modalH, radius, m_display.sMin1(1), Colors::DIVIDER);

        m_display.drawText(modalX + padX, modalY + m_display.s(18), "Guia do Utilizador & Ajuda", m_display.s(22), Colors::TEXT_PRIMARY);
        m_display.drawText(modalX + padX, modalY + m_display.s(45), "Google Drive Cloud Save para Nintendo Switch", m_display.s(13), Colors::CYAN_BASE);
        m_display.drawRect(modalX + padX, modalY + m_display.s(68), innerW, m_display.sMin1(1), Colors::DIVIDER);

        int curY = modalY + m_display.s(88);
        int lineW = innerW - m_display.s(12);

        m_display.drawText(modalX + padX, curY, "Como Funciona a Sincronização:", m_display.s(16), Colors::WARNING);
        curY += m_display.s(26);
        m_display.drawTextTruncated(modalX + padX + m_display.s(12), curY, "• Sincronização sob demanda: execute backup completo ou individual por jogo.", m_display.s(14), lineW, Colors::TEXT_SECONDARY);
        curY += m_display.s(24);
        m_display.drawTextTruncated(modalX + padX + m_display.s(12), curY, "• Restauração seletiva: compare data e tamanho (Drive vs. Local) antes de aplicar.", m_display.s(14), lineW, Colors::TEXT_SECONDARY);
        curY += m_display.s(24);
        m_display.drawTextTruncated(modalX + padX + m_display.s(12), curY, "• Saves compactados em PKZIP e validados por CRC32 bloco a bloco.", m_display.s(14), lineW, Colors::TEXT_SECONDARY);

        curY += m_display.s(36);
        m_display.drawText(modalX + padX, curY, "Requisitos & Proteção de Dados:", m_display.s(16), Colors::WARNING);
        curY += m_display.s(26);
        m_display.drawTextTruncated(modalX + padX + m_display.s(12), curY, "• Credenciais OAuth 2.0 armazenadas em sdmc:/config/gdrive-sync/config.json.", m_display.s(14), lineW, Colors::TEXT_SECONDARY);
        curY += m_display.s(24);
        m_display.drawTextTruncated(modalX + padX + m_display.s(12), curY, "• Backup preventivo local gerado automaticamente antes de sobrescrever save:/.", m_display.s(14), lineW, Colors::TEXT_SECONDARY);
        curY += m_display.s(24);
        m_display.drawTextTruncated(modalX + padX + m_display.s(12), curY, "• Rollback automático e trava RTC contra substituição com relógio descalibrado.", m_display.s(14), lineW, Colors::TEXT_SECONDARY);

        curY += m_display.s(36);
        m_display.drawText(modalX + padX, curY, "Controles & Tela de Toque:", m_display.s(16), Colors::WARNING);
        curY += m_display.s(26);
        m_display.drawTextTruncated(modalX + padX + m_display.s(12), curY, "• [Touchscreen]: Toque diretamente nos cards, miniaturas e rodapé em qualquer tela.", m_display.s(14), lineW, Colors::TEXT_SECONDARY);
        curY += m_display.s(24);
        m_display.drawTextTruncated(modalX + padX + m_display.s(12), curY, "• [D-Pad / Analógico]: Navegar   |   [A]: Confirmar   |   [B]: Voltar   |   [-]: Config   |   [+]: Sair", m_display.s(14), lineW, Colors::TEXT_SECONDARY);

        int footerLineY = modalY + modalH - m_display.s(56);
        int footerCenterY = modalY + modalH - m_display.s(28);
        int promptH = m_display.s(16);
        int glyphR = m_display.s(10);
        m_display.drawRect(modalX + padX, footerLineY, innerW, m_display.sMin1(1), Colors::DIVIDER);

        int btnFontH = std::max(10, (glyphR * 12) / 10);
        int gw = std::max(glyphR * 2, m_display.getFont().measureTextWidth("B", btnFontH) + glyphR);
        int lw = m_display.getFont().measureTextWidth("Fechar", promptH);
        int gap = m_display.s(8);
        int startX = (modalX + modalW - padX) - (gw + gap + lw);
        m_display.drawButtonGlyph(startX, footerCenterY, "B", glyphR);
        m_display.drawText(startX + gw + gap, footerCenterY - promptH / 2 - m_display.sMin1(1), "Fechar", promptH, Colors::TEXT_PRIMARY);
    }

    void UIManager::render() {
        m_display.startFrame();

        Core::Screen curScreen = m_stateMachine.getScreen();
        if (curScreen == Core::Screen::GAME_SELECT) {
            m_screenSelect.render();
        } else if (curScreen == Core::Screen::RESTORE_SELECT) {
            m_screenRestore.render();
        } else if (curScreen == Core::Screen::SETTINGS) {
            renderSettingsScreen();
        } else {
            m_screenMain.render();
        }

        if (curScreen == Core::Screen::OAUTH_MODAL) {
            renderOAuthModal();
        } else if (curScreen == Core::Screen::OPERATION_PROGRESS) {
            renderOperationModal();
        } else if (curScreen == Core::Screen::HELP_MODAL) {
            renderHelpModal();
        }

        m_display.endFrame();
    }

} // namespace UI
