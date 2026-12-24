#include "ui_manager.hpp"
#include "icons.hpp"
#include "../utils/time_util.hpp"
#include <algorithm>
#include <cstdio>

namespace UI {

    UIManager::UIManager(
        Core::StateMachine& stateMachine,
        Core::SyncEngine& syncEngine,
        Network::DriveClient& driveClient,
        Storage::SaveManager& saveManager,
        Network::Updater& updater
    ) : m_stateMachine(stateMachine),
        m_engine(syncEngine),
        m_client(driveClient),
        m_saveManager(saveManager),
        m_updater(updater),
        m_oauth(driveClient),
        m_display(),
        m_textures(),
        m_screenMain(m_display, m_textures, syncEngine, driveClient, saveManager),
        m_screenSelect(m_display, m_textures, saveManager, driveClient),
        m_screenRestore(m_display, m_textures, saveManager, driveClient),
        m_settingsOption(0),
        m_settingsFooterHitCount(0),
        m_updateModalFocus(0),
        m_updateDismissedThisSession(false),
        m_exitForReload(false),
        m_updateReturnScreen(Core::Screen::MAIN) {}

    UIManager::~UIManager() {
        cleanup();
    }

    bool UIManager::init() {
        if (!m_display.init()) return false;
        m_textures.init();
        m_screenMain.refreshSummary();
        m_updater.startCheckAsync(false);
        return true;
    }

    void UIManager::cleanup() {
        m_updater.requestCancel();
        m_textures.cleanup();
        m_display.cleanup();
    }

    Core::SyncEngine& UIManager::beginOperation() noexcept {
        // Nenhuma consulta de saves em segundo plano continua durante uma operação
        m_screenRestore.cancelFetch();
        m_forceUploadArmed = false;
        return m_engine;
    }

    void UIManager::goToMain() {
        m_screenMain.refreshSummary();
        m_screenMain.resetFocusAnimation();
        m_stateMachine.setScreen(Core::Screen::MAIN);
    }

    void UIManager::requestForcedUpload() {
        const Core::OperationSummary summary = m_engine.getSummary();
        if (summary.sizeDropBlocked.empty()) return;
        if (!m_forceUploadArmed) {
            m_forceUploadArmed = true;
            return;
        }
        beginOperation().startBackup(summary.sizeDropBlocked, true);
    }

    void UIManager::onRestoreAction(RestoreTouchAction action) {
        if (action == RestoreTouchAction::BACK) {
            m_screenRestore.cancelFetch();
            if (m_screenRestore.getMode() == RestoreMode::CLOUD) {
                goToMain();
            } else if (m_versionsFromCloud) {
                m_screenRestore.showCloud(m_screenRestore.getVersionsTitleId());
            } else {
                m_stateMachine.setScreen(Core::Screen::GAME_SELECT);
            }
        } else if (action == RestoreTouchAction::OPEN_VERSIONS && m_screenRestore.hasSelectedCandidate()) {
            const RestoreCandidate cand = m_screenRestore.getSelectedCandidate();
            m_versionsFromCloud = true;
            m_screenRestore.showVersions(cand.key, cand.driveFile.owner.empty() ? Storage::ownerTag(cand.key) : cand.driveFile.owner);
        } else if (action == RestoreTouchAction::REFRESH) {
            m_screenRestore.refreshAsync();
        } else if (action == RestoreTouchAction::RESTORE_ALL) {
            beginOperation().startFullRestore();
        } else if (action == RestoreTouchAction::RESTORE_SELECTED && m_screenRestore.hasSelectedCandidate()) {
            const RestoreCandidate cand = m_screenRestore.getSelectedCandidate();
            if (!cand.localPath.empty()) beginOperation().startLocalRestore(cand.key, cand.localPath);
            else beginOperation().startSingleRestore(cand.key, cand.driveFile, m_screenRestore.getMode() == RestoreMode::VERSIONS);
        }
    }

    void UIManager::openSelectedGameVersions() {
        const Storage::SaveKey key = m_screenSelect.getSelectedKey();
        if (key.titleId == 0U) return;
        m_versionsFromCloud = false;
        m_screenRestore.showVersions(key, Storage::ownerTag(key));
        m_stateMachine.setScreen(Core::Screen::RESTORE_SELECT);
    }

    void UIManager::activateMainCard(int sel) {
        if (sel == 0) {
            beginOperation().startFullBackup();
        } else if (sel == 1) {
            m_screenRestore.showCloud();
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
            beginOperation().startTestConnection();
        } else if (option == 1) {
            m_oauth.startDeviceAuth();
            m_stateMachine.setScreen(Core::Screen::OAUTH_MODAL);
        } else if (option == 2) {
            m_updateReturnScreen = Core::Screen::SETTINGS;
            m_updateModalFocus = 0;
            m_updateNotesScroll = 0;
            m_updateFocusLerp.reset();
            auto cur = m_updater.getProgress();
            if (cur.state != Network::UpdateState::UPDATE_AVAILABLE && !m_updater.isBusy()) {
                m_updater.startCheckAsync(true);
            }
            m_stateMachine.setScreen(Core::Screen::UPDATE_MODAL);
        }
    }

    void UIManager::handleInput(u64 kDown) {
        Core::Screen curScreen = m_stateMachine.getScreen();

        if (curScreen == Core::Screen::MAIN) {
            m_screenMain.handleInput(kDown);
#ifdef __SWITCH__
            if (kDown & HidNpadButton_A) {
                m_screenMain.triggerPressFlash();
                activateMainCard(m_screenMain.getSelectedIndex());
            } else if (kDown & HidNpadButton_Y) {
                activateMainCard(3);
            } else if (kDown & HidNpadButton_Minus) {
                m_settingsOption = 0;
                m_settingsFocusLerp.reset();
                m_stateMachine.setScreen(Core::Screen::SETTINGS);
            } else if (kDown & HidNpadButton_X) {
                m_stateMachine.setScreen(Core::Screen::HELP_MODAL);
            }
#endif
        } else if (curScreen == Core::Screen::GAME_SELECT) {
            m_screenSelect.handleInput(kDown);
#ifdef __SWITCH__
            if (kDown & HidNpadButton_B) {
                goToMain();
            } else if (kDown & HidNpadButton_A) {
                u64 tid = m_screenSelect.getSelectedTitleId();
                if (tid != 0) {
                    m_screenSelect.triggerPressFlash();
                    beginOperation().startBackup({m_screenSelect.getSelectedKey()});
                }
            } else if (kDown & HidNpadButton_X) {
                openSelectedGameVersions();
            }
#endif
        } else if (curScreen == Core::Screen::RESTORE_SELECT) {
            onRestoreAction(m_screenRestore.handleInput(kDown));
        } else if (curScreen == Core::Screen::SETTINGS) {
#ifdef __SWITCH__
            if (kDown & (HidNpadButton_Down | HidNpadButton_StickLDown)) {
                m_settingsOption = (m_settingsOption + 1) % 3;
            } else if (kDown & (HidNpadButton_Up | HidNpadButton_StickLUp)) {
                m_settingsOption = (m_settingsOption + 2) % 3;
            } else if ((kDown & HidNpadButton_B) || (kDown & HidNpadButton_Minus)) {
                goToMain();
            } else if (kDown & HidNpadButton_A) {
                m_settingsPressFlash.trigger(m_settingsOption);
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
                if (kDown & HidNpadButton_X) {
                    requestForcedUpload();
                } else if ((kDown & HidNpadButton_A) || (kDown & HidNpadButton_B)) {
                    goToMain();
                }
            }
#endif
        } else if (curScreen == Core::Screen::UPDATE_MODAL) {
#ifdef __SWITCH__
            auto upd = m_updater.getProgress();
            if (upd.state == Network::UpdateState::CHECKING || upd.state == Network::UpdateState::DOWNLOADING) {
                if (kDown & HidNpadButton_B) {
                    m_updater.requestCancel();
                }
            } else if (upd.state == Network::UpdateState::UPDATE_AVAILABLE) {
                if (kDown & (HidNpadButton_Left | HidNpadButton_StickLLeft |
                             HidNpadButton_Right | HidNpadButton_StickLRight)) {
                    m_updateModalFocus = (m_updateModalFocus == 0) ? 1 : 0;
                } else if (kDown & (HidNpadButton_Up | HidNpadButton_StickLUp)) {
                    if (m_updateNotesScroll > 0) {
                        --m_updateNotesScroll;
                    } else if (m_updateNotesMaxScroll == 0) {
                        m_updateModalFocus = (m_updateModalFocus == 0) ? 1 : 0;
                    }
                } else if (kDown & (HidNpadButton_Down | HidNpadButton_StickLDown)) {
                    if (m_updateNotesScroll < m_updateNotesMaxScroll) {
                        ++m_updateNotesScroll;
                    } else if (m_updateNotesMaxScroll == 0) {
                        m_updateModalFocus = (m_updateModalFocus == 0) ? 1 : 0;
                    }
                } else if (kDown & HidNpadButton_A) {
                    m_updatePressFlash.trigger(m_updateModalFocus);
                    if (m_updateModalFocus == 0) {
                        m_updater.startDownloadAndApplyAsync();
                    } else {
                        m_updateDismissedThisSession = true;
                        m_stateMachine.setScreen(m_updateReturnScreen);
                    }
                } else if (kDown & HidNpadButton_B) {
                    m_updateDismissedThisSession = true;
                    m_stateMachine.setScreen(m_updateReturnScreen);
                }
            } else if (upd.state != Network::UpdateState::VALIDATING &&
                       upd.state != Network::UpdateState::APPLYING &&
                       upd.state != Network::UpdateState::READY_TO_RELOAD) {
                if ((kDown & HidNpadButton_A) || (kDown & HidNpadButton_B)) {
                    m_stateMachine.setScreen(m_updateReturnScreen);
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
                m_settingsFocusLerp.reset();
                m_stateMachine.setScreen(Core::Screen::SETTINGS);
            } else if (act == MainTouchAction::OPEN_OAUTH) {
                activateMainCard(3);
            } else if (act == MainTouchAction::EXIT_APP) {
                return true;
            }
        } else if (curScreen == Core::Screen::GAME_SELECT) {
            auto act = m_screenSelect.handleTouch(touch);
            if (act == SelectTouchAction::BACK) {
                goToMain();
            } else if (act == SelectTouchAction::OPEN_HISTORY) {
                openSelectedGameVersions();
            } else if (act == SelectTouchAction::SYNC_SELECTED) {
                u64 tid = m_screenSelect.getSelectedTitleId();
                if (tid != 0) {
                    beginOperation().startBackup({m_screenSelect.getSelectedKey()});
                }
            }
        } else if (curScreen == Core::Screen::RESTORE_SELECT) {
            onRestoreAction(m_screenRestore.handleTouch(touch));
        } else if (curScreen == Core::Screen::SETTINGS) {
            for (size_t i = 0; i < m_settingsFooterHitCount; ++i) {
                if (m_settingsFooterHits[i].bounds.contains(touch.x, touch.y)) {
                    if (m_settingsFooterHits[i].actionId == 0) {
                        goToMain();
                    } else if (m_settingsFooterHits[i].actionId == 1) {
                        m_settingsPressFlash.trigger(m_settingsOption);
                        activateSettingsOption(m_settingsOption);
                    }
                    return false;
                }
            }

            int marginX = m_display.s(30);
            int topY = m_display.s(82);
            int infoH = m_display.s(222);
            int leftW = m_display.s(640);
            int actionStartY = topY + infoH + m_display.s(16);
            int btnH = m_display.s(74);
            int btnGap = m_display.s(12);

            for (int idx = 0; idx < 3; ++idx) {
                Rect btnRect{marginX, actionStartY + idx * (btnH + btnGap), leftW, btnH};
                if (btnRect.contains(touch.x, touch.y)) {
                    m_settingsOption = idx;
                    m_settingsPressFlash.trigger(idx);
                    activateSettingsOption(idx);
                    break;
                }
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
            } else if (touch.y >= modalY + modalH - m_display.s(56) && touch.y < modalY + modalH && touch.x < dispW / 2 &&
                       !m_engine.getSummary().sizeDropBlocked.empty()) {
                requestForcedUpload();
            } else {
                goToMain();
            }
        } else if (curScreen == Core::Screen::UPDATE_MODAL) {
            int modalW = m_display.s(760);
            int modalH = m_display.s(440);
            int modalX = (dispW - modalW) / 2;
            int modalY = (dispH - modalH) / 2;
            Rect modalRect{modalX, modalY, modalW, modalH};
            auto upd = m_updater.getProgress();

            if (upd.state == Network::UpdateState::CHECKING || upd.state == Network::UpdateState::DOWNLOADING) {
                if (touch.y >= modalY + modalH - m_display.s(56) && touch.x >= modalX + modalW - m_display.s(220)) {
                    m_updater.requestCancel();
                }
            } else if (upd.state == Network::UpdateState::UPDATE_AVAILABLE) {
                if (m_updateNotesMaxScroll > 0 && m_updateNotesUpBtn.contains(touch.x, touch.y)) {
                    if (m_updateNotesScroll > 0) --m_updateNotesScroll;
                } else if (m_updateNotesMaxScroll > 0 && m_updateNotesDownBtn.contains(touch.x, touch.y)) {
                    if (m_updateNotesScroll < m_updateNotesMaxScroll) ++m_updateNotesScroll;
                } else if (m_updatePrimaryBtn.contains(touch.x, touch.y)) {
                    m_updateModalFocus = 0;
                    m_updatePressFlash.trigger(0);
                    m_updater.startDownloadAndApplyAsync();
                } else if (m_updateSecondaryBtn.contains(touch.x, touch.y) || !modalRect.contains(touch.x, touch.y)) {
                    m_updatePressFlash.trigger(1);
                    m_updateDismissedThisSession = true;
                    m_stateMachine.setScreen(m_updateReturnScreen);
                } else if (touch.y >= modalY + modalH - m_display.s(56)) {
                    if (touch.x >= modalX + modalW - m_display.s(230)) {
                        m_updateModalFocus = 0;
                        m_updatePressFlash.trigger(0);
                        m_updater.startDownloadAndApplyAsync();
                    } else {
                        m_updateDismissedThisSession = true;
                        m_stateMachine.setScreen(m_updateReturnScreen);
                    }
                }
            } else if (upd.state != Network::UpdateState::VALIDATING &&
                       upd.state != Network::UpdateState::APPLYING &&
                       upd.state != Network::UpdateState::READY_TO_RELOAD) {
                if (!modalRect.contains(touch.x, touch.y) || touch.y >= modalY + modalH - m_display.s(56)) {
                    m_stateMachine.setScreen(m_updateReturnScreen);
                }
            }
        }

        return false;
    }

    void UIManager::update() {
        m_engine.poll();
        m_screenRestore.poll();
        m_updater.poll();
        m_oauth.poll();

        auto upd = m_updater.getProgress();
        if (upd.state == Network::UpdateState::READY_TO_RELOAD) {
            m_exitForReload = true;
            return;
        }

        Core::Screen curScreen = m_stateMachine.getScreen();
        if (upd.state == Network::UpdateState::UPDATE_AVAILABLE &&
            !upd.checkWasManual &&
            !m_updateDismissedThisSession &&
            !m_engine.isRunning() &&
            curScreen == Core::Screen::MAIN) {
            m_updateReturnScreen = Core::Screen::MAIN;
            m_updateModalFocus = 0;
            m_updateNotesScroll = 0;
            m_updateFocusLerp.reset();
            m_stateMachine.setScreen(Core::Screen::UPDATE_MODAL);
            return;
        }

        if (curScreen == Core::Screen::OAUTH_MODAL) {
            if (m_oauth.getStatus().state == Network::OAuthState::AUTHORIZED) {
                m_screenMain.refreshSummary();
                m_stateMachine.setScreen(Core::Screen::MAIN);
            }
        }
    }

    void UIManager::renderSettingsStatic() {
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

        // Coluna Esquerda: Resumo da Conta + 3 Ações com Badges Vetoriais
        int infoH = m_display.s(222);
        m_display.drawRoundedRect(marginX, topY, leftW, infoH, radius, Colors::PANEL_BG);
        m_display.drawRoundedRectOutline(marginX, topY, leftW, infoH, radius, m_display.sMin1(1), Colors::DIVIDER);

        int padX = m_display.s(24);
        int infoInnerW = leftW - 2 * padX;
        int iy = topY + m_display.s(14);
        m_display.drawText(marginX + padX, iy, "Conta & Armazenamento", m_display.s(17), Colors::TEXT_PRIMARY);
        iy += m_display.s(26);
        m_display.drawRect(marginX + padX, iy, infoInnerW, m_display.sMin1(1), Colors::DIVIDER);
        iy += m_display.s(12);

        auto drawSettingInfo = [&](std::string_view label, std::string_view value, u32 col) {
            m_display.drawText(marginX + padX, iy, label, m_display.s(12), Colors::TEXT_MUTED);
            iy += m_display.s(17);
            m_display.drawTextTruncated(marginX + padX, iy, value, m_display.s(15), infoInnerW, col);
            iy += m_display.s(35);
        };

        const std::string& folderName = m_client.getFolderName();
        drawSettingInfo("Pasta de Destino no Google Drive", folderName.empty() ? "Switch Saves" : folderName, Colors::CYAN_BASE);

        const std::string& cid = m_client.getClientId();
        std::string shortCid = cid.empty() ? "Não configurado" : (cid.size() > 28 ? (cid.substr(0, 28) + "...") : cid);
        drawSettingInfo("OAuth Client ID", shortCid, Colors::TEXT_SECONDARY);

        bool configured = m_client.isConfigured();
        drawSettingInfo("Status da Autenticação", configured ? "Conta Google vinculada (Refresh Token ativo)" : "Aguardando vinculação OAuth 2.0", configured ? Colors::SUCCESS_TEXT : Colors::WARNING);

        // Botões interativos na esquerda com badge 40x40 + ChevronRight
        int actionStartY = topY + infoH + m_display.s(16);
        int btnH = m_display.s(74);
        int btnGap = m_display.s(12);
        int badgeSize = m_display.s(40);
        int badgeR = m_display.s(8);
        int chevSz = m_display.s(18);
        Rect focusTarget{};

        auto drawSettingAction = [&](int idx, int y, u32 badgeAccent, std::string_view title, std::string_view sub, u32 subCol) {
            bool focused = (m_settingsOption == idx);
            Rect cardRect{marginX, y, leftW, btnH};
            if (focused) focusTarget = cardRect;

            m_display.drawElevatedSurface(cardRect.x, cardRect.y, cardRect.w, cardRect.h, radius, focused, false, m_settingsPressFlash.alphaFor(idx));

            int badgeX = marginX + m_display.s(18);
            int badgeY = y + (btnH - badgeSize) / 2;
            m_display.drawRoundedRect(badgeX, badgeY, badgeSize, badgeSize, badgeR, Colors::PANEL_BG);
            m_display.drawAARoundedBoxOutline(
                static_cast<float>(badgeX), static_cast<float>(badgeY),
                static_cast<float>(badgeSize), static_cast<float>(badgeSize),
                static_cast<float>(badgeR), static_cast<float>(m_display.sMin1(1)),
                withAlpha(badgeAccent, 88)
            );

            int bCx = badgeX + badgeSize / 2;
            int bCy = badgeY + badgeSize / 2;
            int icoSz = m_display.s(22);
            if (idx == 0) {
                Icons::drawWifiSignal(m_display, bCx, bCy, icoSz, badgeAccent);
            } else if (idx == 1) {
                Icons::drawGoogleDrive(m_display, bCx, bCy, icoSz);
            } else {
                Icons::drawRefreshCircular(m_display, bCx, bCy, icoSz, badgeAccent);
            }

            int chevCx = marginX + leftW - m_display.s(26);
            Icons::drawChevronRight(m_display, chevCx, y + btnH / 2, chevSz, focused ? Colors::CYAN_BASE : Colors::TEXT_MUTED);

            int textX = badgeX + badgeSize + m_display.s(16);
            int textW = (chevCx - chevSz / 2) - textX - m_display.s(12);
            m_display.drawTextTruncated(textX, y + m_display.s(13), title, m_display.s(17), textW, Colors::TEXT_PRIMARY);
            m_display.drawTextTruncated(textX, y + m_display.s(41), sub, m_display.s(13), textW, subCol);
        };

        drawSettingAction(0, actionStartY, Colors::CYAN_BASE, "Testar Conexão e Permissões da API", "Valida token OAuth 2.0, rede TLS e acesso à pasta no Drive", Colors::TEXT_SECONDARY);
        drawSettingAction(1, actionStartY + btnH + btnGap, Colors::DRIVE_BLUE, configured ? "Re-vincular / Trocar Conta Google" : "Vincular Conta Google", "Iniciar pareamento via código de dispositivo em google.com/device", Colors::TEXT_SECONDARY);

        auto upd = m_updater.getProgress();
        std::string updateSub;
        u32 updateSubCol = Colors::TEXT_SECONDARY;
        u32 updateBadgeCol = Colors::SUCCESS_ICON;
        if (upd.state == Network::UpdateState::UPDATE_AVAILABLE) {
            updateSub = "Nova versão disponível (" + upd.release.tagName + ") — pressione A para atualizar";
            updateSubCol = Colors::CYAN_BRIGHT;
            updateBadgeCol = Colors::CYAN_BASE;
        } else {
            updateSub = std::string("Versão atual ") + Core::kAppVersionTag + " — verificar releases no GitHub";
        }
        drawSettingAction(2, actionStartY + 2 * (btnH + btnGap), updateBadgeCol, "Verificar Atualizações", updateSub, updateSubCol);
        m_settingsFocusTarget = focusTarget;

        // Coluna Direita: Diagnóstico / Sistema com micro-ícones
        m_display.drawRoundedRect(rightX, topY, rightW, contentH, radius, Colors::PANEL_BG);
        m_display.drawRoundedRectOutline(rightX, topY, rightW, contentH, radius, m_display.sMin1(1), Colors::DIVIDER);

        int rPad = m_display.s(24);
        int rInnerW = rightW - 2 * rPad;
        int dy = topY + m_display.s(18);
        m_display.drawText(rightX + rPad, dy, "Diagnóstico do Sistema", m_display.s(17), Colors::TEXT_PRIMARY);
        dy += m_display.s(30);
        m_display.drawRect(rightX + rPad, dy, rInnerW, m_display.sMin1(1), Colors::DIVIDER);
        dy += m_display.s(18);

        int diagIcoSz = m_display.s(15);
        int diagLblOffset = m_display.s(23);
        auto drawDiagRow = [&](auto&& iconFn, u32 iconCol, std::string_view label, std::string_view val, u32 valCol) {
            iconFn(m_display, rightX + rPad + diagIcoSz / 2, dy + m_display.s(8), diagIcoSz, iconCol);
            m_display.drawText(rightX + rPad + diagLblOffset, dy, label, m_display.s(13), Colors::TEXT_MUTED);
            dy += m_display.s(20);
            m_display.drawTextTruncated(rightX + rPad, dy, val, m_display.s(16), rInnerW, valCol);
            dy += m_display.s(46);
        };

        std::string_view resStr = m_display.isDocked() ? "1080p Dock (1920x1080)" : "720p Portátil (1280x720)";
        drawDiagRow([](Display& d, int cx, int cy, int sz, u32 col) { Icons::drawMonitor(d, cx, cy, sz, col); }, Colors::CYAN_BASE, "Resolução de Vídeo Atual", resStr, Colors::CYAN_BASE);

        bool rtcSane = Utils::TimeUtil::isTimestampSane(Utils::TimeUtil::getNowUtc());
        drawDiagRow(
            [](Display& d, int cx, int cy, int sz, u32 col) { Icons::drawClock(d, cx, cy, sz, col); },
            rtcSane ? Colors::SUCCESS_TEXT : Colors::WARNING,
            "Trava Temporal RTC",
            rtcSane ? "Ativa (Relógio sincronizado)" : "Bloqueio preventivo (Relógio < 2025)",
            rtcSane ? Colors::SUCCESS_TEXT : Colors::WARNING
        );

        drawDiagRow([](Display& d, int cx, int cy, int sz, u32 col) { Icons::drawShieldCheck(d, cx, cy, sz, col); }, Colors::SUCCESS_TEXT, "Integridade de Dados", "Verificação CRC32 & Rollback transacional", Colors::TEXT_SECONDARY);
        drawDiagRow([](Display& d, int cx, int cy, int sz, u32 col) { Icons::drawLayers(d, cx, cy, sz, col); }, Colors::TEXT_MUTED, "Estrutura na Nuvem", "PKZIP + Lockstep (Raiz + Snapshots)", Colors::TEXT_SECONDARY);
        drawDiagRow([](Display& d, int cx, int cy, int sz, u32 col) { Icons::drawTagVersion(d, cx, cy, sz, col); }, Colors::TEXT_MUTED, "Versão do Software", Core::kAppVersionTag, Colors::TEXT_PRIMARY);

        static constexpr FooterPrompt kPrompts[] = {
            {"B", "Voltar", 0},
            {"A", "Selecionar", 1}
        };
        m_settingsFooterHitCount = sizeof(kPrompts) / sizeof(kPrompts[0]);
        m_display.renderFooterBar(kPrompts, m_settingsFooterHitCount, m_settingsFooterHits.data(), m_settingsFooterHits.size());
    }

    void UIManager::renderSettingsDynamic() {
        if (m_settingsFocusTarget.w > 0 && m_settingsFocusTarget.h > 0) {
            Rect lerped = m_settingsFocusLerp.update(m_settingsFocusTarget);
            m_display.drawFocusBorder(lerped.x, lerped.y, lerped.w, lerped.h, m_display.s(10));
        }
        m_settingsPressFlash.tick();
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

        Icons::drawGoogleDrive(m_display, modalX + padX + m_display.s(13), modalY + m_display.s(32), m_display.s(26));
        m_display.drawText(modalX + padX + m_display.s(38), modalY + m_display.s(20), "Vincular Conta Google", m_display.s(22), Colors::TEXT_PRIMARY);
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

        const Network::OAuthStatus oauth = m_oauth.getStatus();
        if (oauth.state == Network::OAuthState::FAILED) {
            m_display.drawText(modalX + padX, modalY + m_display.s(88), "Não foi possível iniciar o pareamento OAuth 2.0:", m_display.s(17), Colors::ERROR);

            std::string errMsg = oauth.errorMessage;
            if (errMsg.empty()) errMsg = "Erro desconhecido ao contatar oauth2.googleapis.com";
            int boxY = modalY + m_display.s(124);
            int boxH = m_display.s(74);
            m_display.drawRoundedRect(modalX + padX, boxY, innerW, boxH, m_display.s(8), Colors::PANEL_BG);
            m_display.drawRoundedRectOutline(modalX + padX, boxY, innerW, boxH, m_display.s(8), m_display.sMin1(1), Colors::DIVIDER);
            m_display.drawTextTruncated(modalX + padX + m_display.s(16), boxY + m_display.s(26), errMsg, m_display.s(15), innerW - m_display.s(32), Colors::WARNING);

            m_display.drawText(modalX + padX, modalY + m_display.s(220), "Verifique:", m_display.s(15), Colors::TEXT_PRIMARY);
            m_display.drawTextTruncated(modalX + padX + m_display.s(8), modalY + m_display.s(248), "Arquivo sdmc:/config/gdrive-sync/config.json possui client_id válido", m_display.s(14), innerW, Colors::TEXT_SECONDARY);
            m_display.drawTextTruncated(modalX + padX + m_display.s(8), modalY + m_display.s(272), "Conexão Wi-Fi ativa e relógio do Switch ajustado", m_display.s(14), innerW, Colors::TEXT_SECONDARY);
            m_display.drawTextTruncated(modalX + padX + m_display.s(8), modalY + m_display.s(296), "Client ID do tipo TVs e dispositivos de entrada limitada", m_display.s(14), innerW, Colors::TEXT_SECONDARY);

            m_display.drawRect(modalX + padX, footerLineY, innerW, m_display.sMin1(1), Colors::DIVIDER);
            int nextX = drawModalRightPrompt(modalX + modalW - padX, "B", "Fechar", Colors::TEXT_PRIMARY);
            drawModalRightPrompt(nextX, "X", "Tentar Novamente", Colors::CYAN_BASE);
            return;
        }

        m_display.drawText(modalX + padX, modalY + m_display.s(88), "1. No celular ou computador, acesse o endereço abaixo:", m_display.s(16), Colors::TEXT_SECONDARY);
        m_display.drawTextTruncated(modalX + padX, modalY + m_display.s(116), oauth.verificationUrl.empty() ? "Consultando o Google..." : oauth.verificationUrl, m_display.s(20), innerW, Colors::CYAN_BASE);

        m_display.drawText(modalX + padX, modalY + m_display.s(160), "2. Digite o código de ativação exibido abaixo:", m_display.s(16), Colors::TEXT_SECONDARY);

        int codeBoxY = modalY + m_display.s(192);
        int codeBoxH = m_display.s(76);
        m_display.drawRoundedRect(modalX + padX, codeBoxY, innerW, codeBoxH, m_display.s(10), Colors::PANEL_BG);
        m_display.drawRoundedRectOutline(modalX + padX, codeBoxY, innerW, codeBoxH, m_display.s(10), m_display.sMin1(1), Colors::DIVIDER);

        std::string code = oauth.userCode;
        if (code.empty()) code = "GERANDO...";
        int codeH = m_display.s(32);
        int codeW = m_display.getFont().measureTextWidth(code, codeH);
        int codeX = modalX + (modalW - codeW) / 2;
        m_display.drawText(codeX, codeBoxY + (codeBoxH - codeH) / 2 - m_display.sMin1(2), code, codeH, Colors::WARNING);

        int waitIcoSz = m_display.s(14);
        Icons::drawClock(m_display, modalX + padX + waitIcoSz / 2, modalY + m_display.s(300), waitIcoSz, Colors::TEXT_MUTED);
        m_display.drawText(modalX + padX + waitIcoSz + m_display.s(8), modalY + m_display.s(292), "Aguardando confirmação remota da conta no navegador...", m_display.s(14), Colors::TEXT_MUTED);

        m_display.drawRect(modalX + padX, footerLineY, innerW, m_display.sMin1(1), Colors::DIVIDER);
        int nextX = drawModalRightPrompt(modalX + modalW - padX, "B", "Cancelar", Colors::TEXT_PRIMARY);
        drawModalRightPrompt(nextX, "X", "Novo Código", Colors::TEXT_SECONDARY);
    }

    void UIManager::renderOperationModalStatic() {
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
            Icons::drawRefreshCircular(m_display, modalX + padX + m_display.s(12), modalY + m_display.s(32), m_display.s(22), Colors::CYAN_BASE);
            m_display.drawText(modalX + padX + m_display.s(34), modalY + m_display.s(20), "Sincronização em Andamento", m_display.s(22), Colors::TEXT_PRIMARY);
            m_display.drawRect(modalX + padX, modalY + m_display.s(64), innerW, m_display.sMin1(1), Colors::DIVIDER);

            m_display.drawTextTruncated(modalX + padX, modalY + m_display.s(92), m_engine.getCurrentGame(), m_display.s(20), innerW, Colors::CYAN_BASE);
            m_display.drawTextTruncated(modalX + padX, modalY + m_display.s(128), m_engine.getStatusDetail(), m_display.s(16), innerW, Colors::TEXT_SECONDARY);

            m_display.drawRect(modalX + padX, footerLineY, innerW, m_display.sMin1(1), Colors::DIVIDER);
            drawModalFooterBtn("B", "Cancelar Operação", Colors::TEXT_PRIMARY);
        } else {
            auto summary = m_engine.getSummary();
            const bool clean = summary.success && summary.keptCount == 0;
            const std::string_view title = summary.cancelled      ? "Operação Cancelada"
                                         : summary.failCount > 0  ? "Operação Concluída com Falhas"
                                         : clean                  ? "Operação Concluída com Sucesso!"
                                                                  : "Operação Concluída com Avisos";
            u32 titleColor = clean ? Colors::SUCCESS_TEXT : Colors::WARNING;
            u32 badgeColor = clean ? Colors::SUCCESS_ICON : Colors::WARNING;

            int badgeR = m_display.s(16);
            int badgeCx = modalX + padX + badgeR;
            int badgeCy = modalY + m_display.s(32);
            m_display.drawAACircle(static_cast<float>(badgeCx), static_cast<float>(badgeCy), static_cast<float>(badgeR), withAlpha(badgeColor, 42));
            if (clean) {
                Icons::drawCheckCircle(m_display, badgeCx, badgeCy, m_display.s(20), Colors::SUCCESS_TEXT);
            } else {
                Icons::drawWarningTriangle(m_display, badgeCx, badgeCy, m_display.s(20), Colors::WARNING);
            }

            int titleX = badgeCx + badgeR + m_display.s(14);
            m_display.drawTextTruncated(titleX, modalY + m_display.s(20), title, m_display.s(22), modalX + modalW - padX - titleX, titleColor);
            m_display.drawRect(modalX + padX, modalY + m_display.s(64), innerW, m_display.sMin1(1), Colors::DIVIDER);

            int statY = modalY + m_display.s(88);
            m_display.drawText(modalX + padX, statY, "Resumo da Operação:", m_display.s(16), Colors::WARNING);
            statY += m_display.s(32);

            int stIcoSz = m_display.s(15);
            int stTextOffset = m_display.s(24);
            char sBuf[128];

            std::snprintf(sBuf, sizeof(sBuf), "Concluídos com sucesso: %d", summary.successCount);
            Icons::drawCheckCircle(m_display, modalX + padX + stIcoSz / 2, statY + m_display.s(9), stIcoSz, Colors::SUCCESS_TEXT);
            m_display.drawTextTruncated(modalX + padX + stTextOffset, statY, sBuf, m_display.s(16), innerW - stTextOffset, Colors::SUCCESS_TEXT);
            statY += m_display.s(26);

            if (summary.skippedCount > 0) {
                std::snprintf(sBuf, sizeof(sBuf), "Inalterados (pulados): %d", summary.skippedCount);
                Icons::drawShieldCheck(m_display, modalX + padX + stIcoSz / 2, statY + m_display.s(9), stIcoSz, Colors::CYAN_BASE);
                m_display.drawTextTruncated(modalX + padX + stTextOffset, statY, sBuf, m_display.s(16), innerW - stTextOffset, Colors::CYAN_BRIGHT);
                statY += m_display.s(26);
            }

            if (summary.keptCount > 0) {
                std::snprintf(sBuf, sizeof(sBuf), "Save do console preservado: %d", summary.keptCount);
                Icons::drawShieldCheck(m_display, modalX + padX + stIcoSz / 2, statY + m_display.s(9), stIcoSz, Colors::WARNING);
                m_display.drawTextTruncated(modalX + padX + stTextOffset, statY, sBuf, m_display.s(16), innerW - stTextOffset, Colors::WARNING);
                statY += m_display.s(26);
            }

            std::snprintf(sBuf, sizeof(sBuf), "Falhas ou erros: %d", summary.failCount);
            u32 failCol = (summary.failCount == 0) ? Colors::TEXT_SECONDARY : Colors::ERROR;
            Icons::drawWarningTriangle(m_display, modalX + padX + stIcoSz / 2, statY + m_display.s(9), stIcoSz, (summary.failCount == 0) ? Colors::TEXT_MUTED : Colors::ERROR);
            m_display.drawTextTruncated(modalX + padX + stTextOffset, statY, sBuf, m_display.s(16), innerW - stTextOffset, failCol);
            statY += m_display.s(26);

            if (!summary.headline.empty()) {
                Icons::drawFolder(m_display, modalX + padX + stIcoSz / 2, statY + m_display.s(9), stIcoSz, Colors::ACTION_CLOUD);
                m_display.drawTextTruncated(modalX + padX + stTextOffset, statY, summary.headline, m_display.s(15), innerW - stTextOffset, Colors::ACTION_CLOUD);
            }

            int techBoxY = std::max(statY + m_display.s(42), footerLineY - m_display.s(76));
            int techBoxH = m_display.s(56);
            m_display.drawRoundedRect(modalX + padX, techBoxY, innerW, techBoxH, m_display.s(8), Colors::PANEL_BG);
            m_display.drawRoundedRectOutline(modalX + padX, techBoxY, innerW, techBoxH, m_display.s(8), m_display.sMin1(1), Colors::DIVIDER);

            int shieldSz = m_display.s(18);
            int shieldCx = modalX + padX + m_display.s(24);
            int shieldCy = techBoxY + techBoxH / 2;
            const bool canForce = !summary.sizeDropBlocked.empty();
            if (canForce) Icons::drawWarningTriangle(m_display, shieldCx, shieldCy, shieldSz, Colors::WARNING);
            else Icons::drawFolder(m_display, shieldCx, shieldCy, shieldSz, Colors::TEXT_MUTED);
            int techTxtX = shieldCx + shieldSz / 2 + m_display.s(12);
            m_display.drawTextTruncated(
                techTxtX,
                techBoxY + m_display.s(19),
                !canForce           ? "Detalhes em sdmc:/config/gdrive-sync/ (sync.log e restore.log)."
                : m_forceUploadArmed ? "A versão da nuvem será trocada por uma bem menor. Pressione X de novo para confirmar."
                                     : "O save encolheu demais e não foi enviado. Se isso é esperado, use Enviar mesmo assim.",
                m_display.s(14),
                (modalX + padX + innerW - m_display.s(16)) - techTxtX,
                canForce ? Colors::WARNING : Colors::TEXT_MUTED
            );

            m_display.drawRect(modalX + padX, footerLineY, innerW, m_display.sMin1(1), Colors::DIVIDER);
            drawModalFooterBtn("A", "Continuar", Colors::TEXT_PRIMARY);
            if (canForce) {
                const int glyphW = std::max(glyphR * 2, m_display.getFont().measureTextWidth("X", std::max(10, (glyphR * 12) / 10)) + glyphR);
                m_display.drawButtonGlyph(modalX + padX, footerCenterY, "X", glyphR);
                m_display.drawText(modalX + padX + glyphW + m_display.s(8), footerCenterY - promptH / 2 - m_display.sMin1(1),
                                   m_forceUploadArmed ? "Confirmar Envio" : "Enviar mesmo assim", promptH, Colors::WARNING);
            }
        }
    }

    void UIManager::renderOperationModalDynamic() {
        if (!m_engine.isRunning()) return;

        int modalW = m_display.s(740);
        int modalH = m_display.s(410);
        int modalX = (static_cast<int>(m_display.getWidth()) - modalW) / 2;
        int modalY = (static_cast<int>(m_display.getHeight()) - modalH) / 2;
        int padX = m_display.s(32);
        int innerW = modalW - 2 * padX;

        int barX = modalX + padX;
        int barY = modalY + m_display.s(186);
        int barW = innerW;
        int barH = m_display.s(16);
        float p = std::clamp(m_engine.getProgress(), 0.0f, 1.0f);
        m_display.drawProgressBarWithShimmer(barX, barY, barW, barH, m_display.s(6), p, Colors::CYAN_BASE);

        char pctBuf[16];
        std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", static_cast<int>(p * 100.0f));
        int pctH = m_display.s(15);
        int pctW = m_display.getFont().measureTextWidth(pctBuf, pctH);
        m_display.drawText(barX + barW - pctW, barY + m_display.s(26), pctBuf, pctH, Colors::TEXT_SECONDARY);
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

        int curY = modalY + m_display.s(86);
        int secIcoSz = m_display.s(16);
        int secTextX = modalX + padX + secIcoSz + m_display.s(8);
        int bulletX = modalX + padX + m_display.s(24);
        int lineW = modalX + modalW - padX - bulletX;

        auto drawSectionTitle = [&](auto&& iconFn, std::string_view secTitle) {
            iconFn(m_display, modalX + padX + secIcoSz / 2, curY + m_display.s(9), secIcoSz, Colors::WARNING);
            m_display.drawText(secTextX, curY, secTitle, m_display.s(16), Colors::WARNING);
            curY += m_display.s(26);
        };

        auto drawBulletLine = [&](std::string_view text) {
            int dotR = std::max(2, m_display.s(2));
            m_display.fillCircle(bulletX - m_display.s(10), curY + m_display.s(8), dotR, Colors::TEXT_MUTED);
            m_display.drawTextTruncated(bulletX, curY, text, m_display.s(14), lineW, Colors::TEXT_SECONDARY);
            curY += m_display.s(24);
        };

        drawSectionTitle([](Display& d, int cx, int cy, int sz, u32 col) { Icons::drawCloudCheck(d, cx, cy, sz, col); }, "Como Funciona a Sincronização");
        drawBulletLine("Sincronização sob demanda: execute backup completo ou individual por jogo.");
        drawBulletLine("Restauração seletiva: compare data e tamanho (Drive vs. Local) antes de aplicar.");
        drawBulletLine("Saves compactados em PKZIP e validados por CRC32 bloco a bloco.");

        curY += m_display.s(14);
        drawSectionTitle([](Display& d, int cx, int cy, int sz, u32 col) { Icons::drawShieldCheck(d, cx, cy, sz, col); }, "Requisitos & Proteção de Dados");
        drawBulletLine("Credenciais OAuth 2.0 armazenadas em sdmc:/config/gdrive-sync/config.json.");
        drawBulletLine("Backup preventivo local gerado automaticamente antes de sobrescrever save:/.");
        drawBulletLine("Rollback automático e trava RTC contra substituição com relógio descalibrado.");

        curY += m_display.s(14);
        drawSectionTitle([](Display& d, int cx, int cy, int sz, u32 col) { Icons::drawGamepad(d, cx, cy, sz, col, Colors::MODAL_BG); }, "Controles & Tela de Toque");
        drawBulletLine("[Touchscreen]: Toque diretamente nos cards, miniaturas e rodapé em qualquer tela.");
        drawBulletLine("[D-Pad / Analógico]: Navegar   |   [A]: Confirmar   |   [B]: Voltar   |   [-]: Config   |   [+]: Sair");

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

    void UIManager::renderUpdateModalStatic() {
        m_display.drawRect(0, 0, static_cast<int>(m_display.getWidth()), static_cast<int>(m_display.getHeight()), Colors::MODAL_BACKDROP);

        int modalW = m_display.s(760);
        int modalH = m_display.s(440);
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

        auto drawRightPrompt = [&](int rightAnchorX, std::string_view btn, std::string_view label, u32 lblCol) -> int {
            int btnFontH = std::max(10, (glyphR * 12) / 10);
            int gw = std::max(glyphR * 2, m_display.getFont().measureTextWidth(btn, btnFontH) + glyphR);
            int lw = m_display.getFont().measureTextWidth(label, promptH);
            int gap = m_display.s(8);
            int startX = rightAnchorX - (gw + gap + lw);
            m_display.drawButtonGlyph(startX, footerCenterY, btn, glyphR);
            m_display.drawText(startX + gw + gap, footerCenterY - promptH / 2 - m_display.sMin1(1), label, promptH, lblCol);
            return startX - m_display.s(24);
        };

        auto upd = m_updater.getProgress();
        m_updatePrimaryBtn = Rect{};
        m_updateSecondaryBtn = Rect{};

        if (upd.state == Network::UpdateState::CHECKING) {
            Icons::drawRefreshCircular(m_display, modalX + padX + m_display.s(12), modalY + m_display.s(32), m_display.s(22), Colors::CYAN_BASE);
            m_display.drawText(modalX + padX + m_display.s(34), modalY + m_display.s(20), "Verificar Atualizações", m_display.s(22), Colors::TEXT_PRIMARY);
            m_display.drawRect(modalX + padX, modalY + m_display.s(64), innerW, m_display.sMin1(1), Colors::DIVIDER);

            m_display.drawTextTruncated(modalX + padX, modalY + m_display.s(110), "Consultando GitHub Releases...", m_display.s(18), innerW, Colors::CYAN_BASE);
            m_display.drawTextTruncated(modalX + padX, modalY + m_display.s(144), "Buscando última versão estável em Lacas0010/switch-gdrive-cloud-save", m_display.s(14), innerW, Colors::TEXT_SECONDARY);

            m_display.drawRect(modalX + padX, footerLineY, innerW, m_display.sMin1(1), Colors::DIVIDER);
            drawRightPrompt(modalX + modalW - padX, "B", "Cancelar", Colors::TEXT_PRIMARY);
        } else if (upd.state == Network::UpdateState::UPDATE_AVAILABLE) {
            // Badge ciano PackageUpdate ao lado de Atualização Disponível
            int pkgBox = m_display.s(34);
            int pkgY = modalY + m_display.s(15);
            m_display.drawAARoundedBox(
                static_cast<float>(modalX + padX), static_cast<float>(pkgY),
                static_cast<float>(pkgBox), static_cast<float>(pkgBox),
                static_cast<float>(m_display.s(8)), withAlpha(Colors::CYAN_BASE, 36)
            );
            Icons::drawPackageUpdate(m_display, modalX + padX + pkgBox / 2, pkgY + pkgBox / 2, m_display.s(20), Colors::CYAN_BASE);
            m_display.drawText(modalX + padX + pkgBox + m_display.s(12), modalY + m_display.s(20), "Atualização Disponível", m_display.s(22), Colors::TEXT_PRIMARY);
            m_display.drawRect(modalX + padX, modalY + m_display.s(64), innerW, m_display.sMin1(1), Colors::DIVIDER);

            // Pílulas vAtual -> vNova com seta vetorial ArrowRight
            int rowY = modalY + m_display.s(82);
            int vFontH = m_display.s(15);
            int vPillH = m_display.s(28);
            int vPadX = m_display.s(12);

            std::string curTag(Core::kAppVersionTag);
            int curW = m_display.getFont().measureTextWidth(curTag, vFontH) + 2 * vPadX;
            m_display.drawRoundedRect(modalX + padX, rowY, curW, vPillH, m_display.s(6), Colors::PANEL_BG);
            m_display.drawRoundedRectOutline(modalX + padX, rowY, curW, vPillH, m_display.s(6), m_display.sMin1(1), Colors::DIVIDER);
            m_display.drawText(modalX + padX + vPadX, rowY + (vPillH - vFontH) / 2 - m_display.sMin1(1), curTag, vFontH, Colors::TEXT_SECONDARY);

            int arrowSz = m_display.s(18);
            int arrowCx = modalX + padX + curW + m_display.s(16) + arrowSz / 2;
            Icons::drawArrowRight(m_display, arrowCx, rowY + vPillH / 2, arrowSz, Colors::CYAN_BASE);

            int newX = arrowCx + arrowSz / 2 + m_display.s(16);
            int newW = m_display.getFont().measureTextWidth(upd.release.tagName, vFontH) + 2 * vPadX;
            m_display.drawAARoundedBox(
                static_cast<float>(newX), static_cast<float>(rowY),
                static_cast<float>(newW), static_cast<float>(vPillH),
                static_cast<float>(m_display.s(6)), withAlpha(Colors::CYAN_BASE, 36)
            );
            m_display.drawAARoundedBoxOutline(
                static_cast<float>(newX), static_cast<float>(rowY),
                static_cast<float>(newW), static_cast<float>(vPillH),
                static_cast<float>(m_display.s(6)), static_cast<float>(m_display.sMin1(1)),
                withAlpha(Colors::CYAN_BASE, 128)
            );
            m_display.drawText(newX + vPadX, rowY + (vPillH - vFontH) / 2 - m_display.sMin1(1), upd.release.tagName, vFontH, Colors::CYAN_BRIGHT);

            std::string sizeStr = "Tamanho: " + Network::Updater::formatByteSize(upd.release.assetSize);
            int sizeH = m_display.s(15);
            int sizeW = m_display.getFont().measureTextWidth(sizeStr, sizeH);
            m_display.drawText(modalX + modalW - padX - sizeW, rowY + m_display.s(6), sizeStr, sizeH, Colors::TEXT_SECONDARY);

            int notesY = modalY + m_display.s(126);
            int notesH = m_display.s(162);
            m_display.drawRoundedRect(modalX + padX, notesY, innerW, notesH, m_display.s(8), Colors::PANEL_BG);
            m_display.drawRoundedRectOutline(modalX + padX, notesY, innerW, notesH, m_display.s(8), m_display.sMin1(1), Colors::DIVIDER);

            m_updateNotesUpBtn = Rect{};
            m_updateNotesDownBtn = Rect{};

            int notesFontH = m_display.s(14);
            int scrollRailW = m_display.s(36);
            int wrapAvailW = innerW - m_display.s(32) - scrollRailW;
            std::string_view notes = upd.release.releaseNotes;

            if (notes.empty()) {
                m_updateNotesMaxScroll = 0;
                m_updateNotesScroll = 0;
                m_display.drawTextTruncated(
                    modalX + padX + m_display.s(16),
                    notesY + m_display.s(20),
                    "Nova versão oficial disponível no GitHub Releases (" + upd.release.assetName + ").",
                    notesFontH,
                    innerW - m_display.s(32),
                    Colors::TEXT_SECONDARY
                );
            } else {
                if (notes != m_updateNotesCachedSource || wrapAvailW != m_updateNotesCachedWidth) {
                    m_updateNotesCachedSource.assign(notes);
                    m_updateNotesCachedWidth = wrapAvailW;
                    m_updateNotesLines = m_display.getFont().wrapText(notes, notesFontH, wrapAvailW);
                    m_updateNotesScroll = 0;
                }

                static constexpr int kMaxVisibleNotesLines = 5;
                int totalLines = static_cast<int>(m_updateNotesLines.size());
                m_updateNotesMaxScroll = std::max(0, totalLines - kMaxVisibleNotesLines);
                m_updateNotesScroll = std::clamp(m_updateNotesScroll, 0, m_updateNotesMaxScroll);

                int lineY = notesY + m_display.s(18);
                int lineStep = m_display.s(26);
                int endIdx = std::min(totalLines, m_updateNotesScroll + kMaxVisibleNotesLines);
                for (int idx = m_updateNotesScroll; idx < endIdx; ++idx) {
                    const std::string& lineText = m_updateNotesLines[static_cast<size_t>(idx)];
                    bool showMoreEllipsis = (idx + 1 == endIdx) && (endIdx < totalLines);
                    if (showMoreEllipsis && !lineText.empty()) {
                        std::string withMore = lineText + " ...";
                        m_display.drawTextTruncated(
                            modalX + padX + m_display.s(16),
                            lineY,
                            withMore,
                            notesFontH,
                            wrapAvailW,
                            Colors::TEXT_SECONDARY
                        );
                    } else if (!lineText.empty()) {
                        m_display.drawText(
                            modalX + padX + m_display.s(16),
                            lineY,
                            lineText,
                            notesFontH,
                            Colors::TEXT_SECONDARY
                        );
                    }
                    lineY += lineStep;
                }

                if (m_updateNotesMaxScroll > 0) {
                    int railX = modalX + padX + innerW - scrollRailW;
                    int btnSz = m_display.s(26);
                    m_updateNotesUpBtn = Rect{railX, notesY + m_display.s(10), btnSz, btnSz};
                    m_updateNotesDownBtn = Rect{railX, notesY + notesH - m_display.s(10) - btnSz, btnSz, btnSz};
                    Icons::drawChevronUp(
                        m_display,
                        m_updateNotesUpBtn.x + btnSz / 2,
                        m_updateNotesUpBtn.y + btnSz / 2,
                        m_display.s(14),
                        (m_updateNotesScroll > 0) ? Colors::CYAN_BASE : Colors::TEXT_MUTED
                    );
                    Icons::drawChevronDown(
                        m_display,
                        m_updateNotesDownBtn.x + btnSz / 2,
                        m_updateNotesDownBtn.y + btnSz / 2,
                        m_display.s(14),
                        (m_updateNotesScroll < m_updateNotesMaxScroll) ? Colors::CYAN_BASE : Colors::TEXT_MUTED
                    );
                }
            }

            // Botões navegáveis (D-Pad + Touchscreen) com FocusLerp e CloudDownload
            int btnY = modalY + m_display.s(310);
            int btnH = m_display.s(48);
            int primW = m_display.s(226);
            int secW = m_display.s(176);
            int btnGap = m_display.s(16);

            m_updatePrimaryBtn = Rect{modalX + modalW - padX - primW, btnY, primW, btnH};
            m_updateSecondaryBtn = Rect{m_updatePrimaryBtn.x - btnGap - secW, btnY, secW, btnH};

            auto drawModalActionBtn = [&](const Rect& r, int btnId, std::string_view lbl, bool primaryStyle, bool focused) {
                u32 bg = focused ? (primaryStyle ? Colors::CYAN_BASE : Colors::CARD_FOCUS) : Colors::CARD_IDLE;
                u32 fg = (focused && primaryStyle) ? Colors::TEXT_DARK : Colors::TEXT_PRIMARY;
                m_display.drawRoundedRect(r.x, r.y, r.w, r.h, m_display.s(8), bg);
                m_display.drawRoundedRectOutline(r.x, r.y, r.w, r.h, m_display.s(8), m_display.sMin1(1), Colors::DIVIDER);
                u8 flashA = m_updatePressFlash.alphaFor(btnId);
                if (flashA > 0) {
                    m_display.drawAARoundedBox(
                        static_cast<float>(r.x), static_cast<float>(r.y),
                        static_cast<float>(r.w), static_cast<float>(r.h),
                        static_cast<float>(m_display.s(8)), withAlpha(Colors::TEXT_PRIMARY, flashA)
                    );
                }

                int lblH = m_display.s(16);
                int lblW = m_display.getFont().measureTextWidth(lbl, lblH);
                if (primaryStyle) {
                    int icoSz = m_display.s(17);
                    int icoGap = m_display.s(8);
                    int totW = icoSz + icoGap + lblW;
                    int cx = r.x + (r.w - totW) / 2;
                    Icons::drawCloudDownload(m_display, cx + icoSz / 2, r.y + r.h / 2, icoSz, fg, bg);
                    m_display.drawText(cx + icoSz + icoGap, r.y + (r.h - lblH) / 2 - m_display.sMin1(1), lbl, lblH, fg);
                } else {
                    m_display.drawText(r.x + (r.w - lblW) / 2, r.y + (r.h - lblH) / 2 - m_display.sMin1(1), lbl, lblH, fg);
                }
            };

            drawModalActionBtn(m_updateSecondaryBtn, 1, "Agora Não", false, m_updateModalFocus == 1);
            drawModalActionBtn(m_updatePrimaryBtn, 0, "Atualizar Agora", true, m_updateModalFocus == 0);

            m_display.drawRect(modalX + padX, footerLineY, innerW, m_display.sMin1(1), Colors::DIVIDER);
            int nextX = drawRightPrompt(modalX + modalW - padX, "A", "Atualizar Agora", Colors::TEXT_PRIMARY);
            drawRightPrompt(nextX, "B", "Agora Não", Colors::TEXT_SECONDARY);
        } else if (upd.state == Network::UpdateState::DOWNLOADING ||
                   upd.state == Network::UpdateState::VALIDATING ||
                   upd.state == Network::UpdateState::APPLYING) {
            Icons::drawCloudDownload(m_display, modalX + padX + m_display.s(12), modalY + m_display.s(32), m_display.s(22), Colors::CYAN_BASE, Colors::MODAL_BG);
            m_display.drawText(modalX + padX + m_display.s(34), modalY + m_display.s(20), "Atualizando Aplicativo", m_display.s(22), Colors::TEXT_PRIMARY);
            m_display.drawRect(modalX + padX, modalY + m_display.s(64), innerW, m_display.sMin1(1), Colors::DIVIDER);

            m_display.drawTextTruncated(modalX + padX, modalY + m_display.s(144), m_updater.getTargetNroPath(), m_display.s(14), innerW, Colors::TEXT_MUTED);

            m_display.drawRect(modalX + padX, footerLineY, innerW, m_display.sMin1(1), Colors::DIVIDER);
            if (upd.state == Network::UpdateState::DOWNLOADING) {
                drawRightPrompt(modalX + modalW - padX, "B", "Cancelar", Colors::TEXT_PRIMARY);
            }
        } else {
            std::string title = "Atualização";
            std::string detail = upd.statusDetail;
            u32 titleCol = Colors::TEXT_PRIMARY;
            u32 boxBorder = Colors::DIVIDER;

            if (upd.state == Network::UpdateState::UP_TO_DATE) {
                title = "Aplicativo Atualizado";
                titleCol = Colors::SUCCESS_TEXT;
                detail = std::string("Você já está na versão mais recente (") + Core::kAppVersionTag + ").";
            } else if (upd.state == Network::UpdateState::COMPLETED_MANUAL_RESTART) {
                title = "Atualização Concluída";
                titleCol = Colors::SUCCESS_TEXT;
                boxBorder = Colors::SUCCESS_ICON;
            } else if (upd.state == Network::UpdateState::CANCELLED) {
                title = "Atualização Cancelada";
                titleCol = Colors::WARNING;
            } else if (upd.state == Network::UpdateState::FAILED) {
                title = "Falha na Atualização";
                titleCol = Colors::ERROR;
                boxBorder = Colors::ERROR;
            }

            if (upd.state == Network::UpdateState::UP_TO_DATE || upd.state == Network::UpdateState::COMPLETED_MANUAL_RESTART) {
                Icons::drawCheckCircle(m_display, modalX + padX + m_display.s(12), modalY + m_display.s(32), m_display.s(22), titleCol);
            } else {
                Icons::drawWarningTriangle(m_display, modalX + padX + m_display.s(12), modalY + m_display.s(32), m_display.s(22), titleCol);
            }

            m_display.drawText(modalX + padX + m_display.s(34), modalY + m_display.s(20), title, m_display.s(22), titleCol);
            m_display.drawRect(modalX + padX, modalY + m_display.s(64), innerW, m_display.sMin1(1), Colors::DIVIDER);

            int boxY = modalY + m_display.s(98);
            int boxH = m_display.s(140);
            m_display.drawRoundedRect(modalX + padX, boxY, innerW, boxH, m_display.s(8), Colors::PANEL_BG);
            m_display.drawRoundedRectOutline(modalX + padX, boxY, innerW, boxH, m_display.s(8), m_display.sMin1(1), boxBorder);

            m_display.drawTextTruncated(modalX + padX + m_display.s(18), boxY + m_display.s(26), detail, m_display.s(17), innerW - m_display.s(36), Colors::TEXT_PRIMARY);
            if (!upd.errorMessage.empty()) {
                m_display.drawTextTruncated(modalX + padX + m_display.s(18), boxY + m_display.s(70), upd.errorMessage, m_display.s(14), innerW - m_display.s(36), Colors::WARNING);
            }

            m_display.drawRect(modalX + padX, footerLineY, innerW, m_display.sMin1(1), Colors::DIVIDER);
            drawRightPrompt(modalX + modalW - padX, "A", "Fechar", Colors::TEXT_PRIMARY);
        }
    }

    void UIManager::renderUpdateModalDynamic() {
        int modalW = m_display.s(760);
        int modalH = m_display.s(440);
        int modalX = (static_cast<int>(m_display.getWidth()) - modalW) / 2;
        int modalY = (static_cast<int>(m_display.getHeight()) - modalH) / 2;
        int padX = m_display.s(32);
        int innerW = modalW - 2 * padX;

        auto upd = m_updater.getProgress();
        if (upd.state == Network::UpdateState::CHECKING) {
            m_display.drawProgressBarWithShimmer(modalX + padX, modalY + m_display.s(206), innerW, m_display.s(14), m_display.s(6), 0.35f, Colors::CYAN_BASE);
        } else if (upd.state == Network::UpdateState::UPDATE_AVAILABLE) {
            Rect focusTarget = (m_updateModalFocus == 0) ? m_updatePrimaryBtn : m_updateSecondaryBtn;
            Rect lerped = m_updateFocusLerp.update(focusTarget);
            m_display.drawFocusBorder(lerped.x, lerped.y, lerped.w, lerped.h, m_display.s(8));
            m_updatePressFlash.tick();
        } else if (upd.state == Network::UpdateState::DOWNLOADING ||
                   upd.state == Network::UpdateState::VALIDATING ||
                   upd.state == Network::UpdateState::APPLYING) {
            std::string stageText;
            float frac = 0.0f;
            if (upd.state == Network::UpdateState::DOWNLOADING) {
                std::string dlStr = Network::Updater::formatByteSize(upd.bytesDownloaded);
                if (upd.totalBytes > 0) {
                    std::string totStr = Network::Updater::formatByteSize(upd.totalBytes);
                    stageText = "Baixando " + upd.release.tagName + " (" + dlStr + " / " + totStr + ")...";
                    frac = std::clamp(static_cast<float>(upd.bytesDownloaded) / static_cast<float>(upd.totalBytes), 0.0f, 1.0f);
                } else {
                    stageText = "Baixando " + upd.release.tagName + " (" + dlStr + ")...";
                }
            } else if (upd.state == Network::UpdateState::VALIDATING) {
                stageText = "Validando pacote NRO...";
                frac = 1.0f;
            } else {
                stageText = "Aplicando atualização e reiniciando...";
                frac = 1.0f;
            }

            m_display.drawTextTruncated(modalX + padX, modalY + m_display.s(110), stageText, m_display.s(18), innerW, Colors::CYAN_BASE);

            int barX = modalX + padX;
            int barY = modalY + m_display.s(204);
            m_display.drawProgressBarWithShimmer(barX, barY, innerW, m_display.s(16), m_display.s(6), frac, Colors::CYAN_BASE);

            char pctBuf[16];
            std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", static_cast<int>(frac * 100.0f));
            int pctH = m_display.s(15);
            int pctW = m_display.getFont().measureTextWidth(pctBuf, pctH);
            m_display.drawText(barX + innerW - pctW, barY + m_display.s(26), pctBuf, pctH, Colors::TEXT_SECONDARY);
        }
    }

    uint64_t UIManager::computeCompositeStaticKey(Core::Screen curScreen) const {
        uint64_t h = 14695981039346656037ULL;
        h = fnv1aMix(h, static_cast<uint64_t>(curScreen));
        h = fnv1aMix(h, static_cast<uint64_t>(m_display.getWidth()));
        h = fnv1aMix(h, static_cast<uint64_t>(m_display.getHeight()));
        h = fnv1aMix(h, m_display.isDocked() ? 1ULL : 0ULL);

        if (curScreen == Core::Screen::GAME_SELECT) {
            h = fnv1aMix(h, m_screenSelect.getStaticStateKey());
        } else if (curScreen == Core::Screen::RESTORE_SELECT) {
            h = fnv1aMix(h, m_screenRestore.getStaticStateKey());
        } else if (curScreen == Core::Screen::SETTINGS) {
            h = fnv1aMix(h, static_cast<uint64_t>(m_settingsOption));
            h = fnv1aMix(h, static_cast<uint64_t>(m_settingsPressFlash.framesLeft));
            h = fnv1aMix(h, static_cast<uint64_t>(m_settingsPressFlash.targetId));
            h = fnv1aMix(h, m_client.isConfigured() ? 1ULL : 0ULL);
            h = fnv1aMixStr(h, m_client.getFolderName());
            h = fnv1aMixStr(h, m_client.getClientId());
            h = fnv1aMix(h, Utils::TimeUtil::isTimestampSane(Utils::TimeUtil::getNowUtc()) ? 1ULL : 0ULL);
            auto upd = m_updater.getProgress();
            h = fnv1aMix(h, static_cast<uint64_t>(upd.state));
            h = fnv1aMixStr(h, upd.release.tagName);
        } else {
            h = fnv1aMix(h, m_screenMain.getStaticStateKey());
        }

        if (curScreen == Core::Screen::OAUTH_MODAL) {
            const Network::OAuthStatus oauth = m_oauth.getStatus();
            h = fnv1aMix(h, static_cast<uint64_t>(oauth.state));
            h = fnv1aMixStr(h, oauth.errorMessage);
            h = fnv1aMixStr(h, oauth.verificationUrl);
            h = fnv1aMixStr(h, oauth.userCode);
        } else if (curScreen == Core::Screen::OPERATION_PROGRESS) {
            bool running = m_engine.isRunning();
            h = fnv1aMix(h, running ? 1ULL : 0ULL);
            if (running) {
                h = fnv1aMixStr(h, m_engine.getCurrentGame());
                h = fnv1aMixStr(h, m_engine.getStatusDetail());
            } else {
                auto summary = m_engine.getSummary();
                h = fnv1aMix(h, (summary.success ? 1ULL : 0ULL) | (summary.cancelled ? 2ULL : 0ULL) | (m_forceUploadArmed ? 4ULL : 0ULL));
                h = fnv1aMix(h, static_cast<uint64_t>(summary.keptCount));
                h = fnv1aMix(h, static_cast<uint64_t>(summary.sizeDropBlocked.size()));
                h = fnv1aMix(h, static_cast<uint64_t>(summary.successCount));
                h = fnv1aMix(h, static_cast<uint64_t>(summary.skippedCount));
                h = fnv1aMix(h, static_cast<uint64_t>(summary.failCount));
                h = fnv1aMixStr(h, summary.headline);
            }
        } else if (curScreen == Core::Screen::UPDATE_MODAL) {
            auto upd = m_updater.getProgress();
            h = fnv1aMix(h, static_cast<uint64_t>(upd.state));
            h = fnv1aMixStr(h, upd.release.tagName);
            h = fnv1aMixStr(h, upd.release.assetName);
            h = fnv1aMix(h, static_cast<uint64_t>(upd.release.assetSize));
            h = fnv1aMixStr(h, upd.release.releaseNotes);
            h = fnv1aMixStr(h, m_updater.getTargetNroPath());
            h = fnv1aMixStr(h, upd.statusDetail);
            h = fnv1aMixStr(h, upd.errorMessage);
            h = fnv1aMix(h, static_cast<uint64_t>(m_updateModalFocus));
            h = fnv1aMix(h, static_cast<uint64_t>(m_updateNotesScroll));
            h = fnv1aMix(h, static_cast<uint64_t>(m_updatePressFlash.framesLeft));
            h = fnv1aMix(h, static_cast<uint64_t>(m_updatePressFlash.targetId));
        } else if (curScreen == Core::Screen::HELP_MODAL) {
            h = fnv1aMix(h, 0x48454C50ULL);
        }

        return h;
    }

    void UIManager::renderStaticContent(Core::Screen curScreen) {
        if (curScreen == Core::Screen::GAME_SELECT) {
            m_screenSelect.renderStatic();
        } else if (curScreen == Core::Screen::RESTORE_SELECT) {
            m_screenRestore.renderStatic();
        } else if (curScreen == Core::Screen::SETTINGS) {
            renderSettingsStatic();
        } else {
            m_screenMain.renderStatic();
        }

        if (curScreen == Core::Screen::OAUTH_MODAL) {
            renderOAuthModal();
        } else if (curScreen == Core::Screen::OPERATION_PROGRESS) {
            renderOperationModalStatic();
        } else if (curScreen == Core::Screen::HELP_MODAL) {
            renderHelpModal();
        } else if (curScreen == Core::Screen::UPDATE_MODAL) {
            renderUpdateModalStatic();
        }
    }

    void UIManager::renderDynamicContent(Core::Screen curScreen) {
        if (curScreen == Core::Screen::MAIN) {
            m_screenMain.renderDynamic();
        } else if (curScreen == Core::Screen::GAME_SELECT) {
            m_screenSelect.renderDynamic();
        } else if (curScreen == Core::Screen::RESTORE_SELECT) {
            m_screenRestore.renderDynamic();
        } else if (curScreen == Core::Screen::SETTINGS) {
            renderSettingsDynamic();
        } else if (curScreen == Core::Screen::OPERATION_PROGRESS) {
            renderOperationModalDynamic();
        } else if (curScreen == Core::Screen::UPDATE_MODAL) {
            renderUpdateModalDynamic();
        }
    }

    void UIManager::render() {
        m_display.startFrame();

        Core::Screen curScreen = m_stateMachine.getScreen();
        uint64_t staticKey = computeCompositeStaticKey(curScreen);
        if (m_display.beginStaticLayer(staticKey)) {
            renderStaticContent(curScreen);
            m_display.endStaticLayer(staticKey);
        }
        renderDynamicContent(curScreen);

        m_display.endFrame();
    }

} // namespace UI
