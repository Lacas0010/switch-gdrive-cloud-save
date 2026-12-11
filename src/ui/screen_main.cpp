#include "screen_main.hpp"
#include "icons.hpp"
#include "../utils/time_util.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace UI {

    namespace {
        static std::string resolveActiveProfileLabel(AccountUid uid) {
#ifdef __SWITCH__
            Result rc = accountInitialize(AccountServiceType_Administrator);
            if (R_FAILED(rc)) {
                rc = accountInitialize(AccountServiceType_System);
                if (R_FAILED(rc)) {
                    rc = accountInitialize(AccountServiceType_Application);
                }
            }
            if (R_SUCCEEDED(rc)) {
                auto guard = Core::makeScopeGuard([]() {
                    accountExit();
                });
                AccountProfile profile{};
                if (R_SUCCEEDED(accountGetProfile(&profile, uid))) {
                    AccountProfileBase base{};
                    Result prc = accountProfileGet(&profile, nullptr, &base);
                    accountProfileClose(&profile);
                    if (R_SUCCEEDED(prc)) {
                        const char* nul = static_cast<const char*>(std::memchr(base.nickname, '\0', sizeof(base.nickname)));
                        size_t len = nul ? static_cast<size_t>(nul - base.nickname) : sizeof(base.nickname);
                        if (len > 0) {
                            return std::string(base.nickname, len);
                        }
                    }
                }
            }
#endif
            std::string uidStr = Storage::SaveManager::formatUid(uid);
            bool allZero = uidStr.empty() || std::all_of(uidStr.begin(), uidStr.end(), [](char c) { return c == '0'; });
            if (allZero) {
                return "Não identificado";
            }
            if (uidStr.size() >= 8) {
                return "ID " + uidStr.substr(0, 4) + "-" + uidStr.substr(4, 4);
            }
            return "ID " + uidStr;
        }
    } // namespace

    ScreenMain::ScreenMain(
        Display& display,
        TextureCache& textures,
        Core::SyncEngine& engine,
        Network::DriveClient& client,
        Storage::SaveManager& saveManager
    ) : m_display(display),
        m_textures(textures),
        m_engine(engine),
        m_client(client),
        m_saveManager(saveManager),
        m_selectedCard(client.isConfigured() ? 0 : 3),
        m_lastTopColumn(0),
        m_lastConfigured(client.isConfigured()),
        m_profileLabel("Não identificado"),
        m_lastBackupTime(0),
        m_footerHitCount(0) {
        refreshSummary();
    }

    void ScreenMain::refreshSummary() {
        AccountUid uid = m_engine.getActiveUid();
        m_profileLabel = resolveActiveProfileLabel(uid);
        m_detectedGames = m_saveManager.listAvailableSaves(uid);

        std::time_t latestTs = 0;
        for (const auto& info : m_detectedGames) {
            if (info.lastModified > latestTs) {
                latestTs = info.lastModified;
            }
        }
        m_lastBackupTime = latestTs;

        size_t warmCount = std::min<size_t>(m_detectedGames.size(), 6);
        for (size_t i = 0; i < warmCount; ++i) {
            m_textures.getGameMetadata(m_detectedGames[i].titleId);
        }
        ++m_dataRevision;

        ensureFocusConsistent();
    }

    void ScreenMain::ensureFocusConsistent() {
        bool configured = m_client.isConfigured();
        if (configured != m_lastConfigured) {
            m_lastConfigured = configured;
            if (configured && m_selectedCard == 3) {
                m_selectedCard = m_lastTopColumn;
            } else if (!configured && m_selectedCard != 3) {
                m_selectedCard = 3;
            }
            m_focusLerp.reset();
        }
        if (configured && m_selectedCard == 3) {
            m_selectedCard = m_lastTopColumn;
        }
    }

    ScreenMain::BentoLayout ScreenMain::computeBentoLayout(bool configured) const noexcept {
        BentoLayout layout{};
        int dispW = static_cast<int>(m_display.getWidth());
        int dispH = static_cast<int>(m_display.getHeight());

        int marginX = m_display.s(30);
        int topY = m_display.s(82);
        int footerH = m_display.s(56);
        int panelH = dispH - topY - footerH - m_display.s(18);
        int panelW = m_display.s(354);
        int gap = m_display.s(16);

        int rx = marginX + panelW + m_display.s(20);
        int rw = dispW - rx - marginX;

        if (configured) {
            layout.hasLinkBanner = false;
            int topH = (panelH - gap) * 52 / 100;
            int botH = panelH - gap - topH;
            int halfW = (rw - gap) / 2;

            layout.backupCard = Rect{rx, topY, halfW, topH};
            layout.restoreCard = Rect{rx + halfW + gap, topY, rw - halfW - gap, topH};
            layout.manageCard = Rect{rx, topY + topH + gap, rw, botH};
        } else {
            layout.hasLinkBanner = true;
            int bannerH = m_display.s(124);
            int midH = m_display.s(176);
            int botH = panelH - bannerH - midH - (2 * gap);
            int halfW = (rw - gap) / 2;

            layout.linkBanner = Rect{rx, topY, rw, bannerH};
            layout.backupCard = Rect{rx, topY + bannerH + gap, halfW, midH};
            layout.restoreCard = Rect{rx + halfW + gap, topY + bannerH + gap, rw - halfW - gap, midH};
            layout.manageCard = Rect{rx, topY + bannerH + gap + midH + gap, rw, botH};
        }

        return layout;
    }

    void ScreenMain::handleInput(u64 kDown) {
        ensureFocusConsistent();
#ifdef __SWITCH__
        bool configured = m_client.isConfigured();
        bool moveLeft = (kDown & (HidNpadButton_Left | HidNpadButton_StickLLeft)) != 0;
        bool moveRight = (kDown & (HidNpadButton_Right | HidNpadButton_StickLRight)) != 0;
        bool moveUp = (kDown & (HidNpadButton_Up | HidNpadButton_StickLUp)) != 0;
        bool moveDown = (kDown & (HidNpadButton_Down | HidNpadButton_StickLDown)) != 0;

        if (configured) {
            if (m_selectedCard == 0 || m_selectedCard == 1) {
                if (moveLeft) {
                    m_selectedCard = 0;
                    m_lastTopColumn = 0;
                } else if (moveRight) {
                    m_selectedCard = 1;
                    m_lastTopColumn = 1;
                } else if (moveDown) {
                    m_lastTopColumn = m_selectedCard;
                    m_selectedCard = 2;
                }
            } else if (m_selectedCard == 2) {
                if (moveUp) {
                    m_selectedCard = m_lastTopColumn;
                } else if (moveLeft) {
                    m_lastTopColumn = 0;
                } else if (moveRight) {
                    m_lastTopColumn = 1;
                }
            }
        } else {
            if (m_selectedCard == 3) {
                if (moveDown) {
                    m_selectedCard = m_lastTopColumn;
                }
            } else if (m_selectedCard == 0 || m_selectedCard == 1) {
                if (moveUp) {
                    m_lastTopColumn = m_selectedCard;
                    m_selectedCard = 3;
                } else if (moveLeft) {
                    m_selectedCard = 0;
                    m_lastTopColumn = 0;
                } else if (moveRight) {
                    m_selectedCard = 1;
                    m_lastTopColumn = 1;
                } else if (moveDown) {
                    m_lastTopColumn = m_selectedCard;
                    m_selectedCard = 2;
                }
            } else if (m_selectedCard == 2) {
                if (moveUp) {
                    m_selectedCard = m_lastTopColumn;
                }
            }
        }
#else
        (void)kDown;
#endif
    }

    MainTouchAction ScreenMain::handleTouch(const TouchEvent& touch) {
        if (!touch.tapped) return MainTouchAction::NONE;
        ensureFocusConsistent();

        for (size_t i = 0; i < m_footerHitCount; ++i) {
            if (m_footerHits[i].bounds.contains(touch.x, touch.y)) {
                return static_cast<MainTouchAction>(m_footerHits[i].actionId);
            }
        }

        BentoLayout layout = computeBentoLayout(m_client.isConfigured());

        if (layout.hasLinkBanner && layout.linkBanner.contains(touch.x, touch.y)) {
            m_selectedCard = 3;
            m_pressFlash.trigger(3);
            return MainTouchAction::ACTIVATE_CARD;
        }
        if (layout.backupCard.contains(touch.x, touch.y)) {
            m_selectedCard = 0;
            m_lastTopColumn = 0;
            m_pressFlash.trigger(0);
            return MainTouchAction::ACTIVATE_CARD;
        }
        if (layout.restoreCard.contains(touch.x, touch.y)) {
            m_selectedCard = 1;
            m_lastTopColumn = 1;
            m_pressFlash.trigger(1);
            return MainTouchAction::ACTIVATE_CARD;
        }
        if (layout.manageCard.contains(touch.x, touch.y)) {
            m_selectedCard = 2;
            m_pressFlash.trigger(2);
            return MainTouchAction::ACTIVATE_CARD;
        }

        return MainTouchAction::NONE;
    }

    uint64_t ScreenMain::getStaticStateKey() const noexcept {
        uint64_t h = 14695981039346656037ULL;
        bool configured = m_client.isConfigured();
        h = fnv1aMix(h, static_cast<uint64_t>(m_selectedCard));
        h = fnv1aMix(h, configured ? 1ULL : 0ULL);
        h = fnv1aMix(h, m_dataRevision);
        h = fnv1aMixStr(h, m_profileLabel);
        h = fnv1aMixStr(h, m_client.getFolderName());
        h = fnv1aMix(h, static_cast<uint64_t>(m_detectedGames.size()));
        h = fnv1aMix(h, static_cast<uint64_t>(m_lastBackupTime));
        u8 activeFlash = (m_pressFlash.framesLeft > 0) ? m_pressFlash.alphaFor(m_pressFlash.targetId) : 0;
        h = fnv1aMix(h, (static_cast<uint64_t>(m_pressFlash.targetId) << 8) | static_cast<uint64_t>(activeFlash));
        return h;
    }

    void ScreenMain::renderHeader(bool drawDynamicDot) {
        int dispW = static_cast<int>(m_display.getWidth());
        int headerH = m_display.s(64);
        int marginX = m_display.s(30);

        m_display.drawRect(0, 0, dispW, headerH, Colors::CANVAS_BG);

        // Barra vertical fina Switch Cyan + Título + Versão discreta
        m_display.drawRoundedRect(marginX, m_display.s(17), m_display.s(4), m_display.s(30), m_display.s(2), Colors::CYAN_BASE);

        int titleX = marginX + m_display.s(14);
        int titleH = m_display.s(24);
        static constexpr std::string_view kTitle = "Google Drive Cloud Save";
        m_display.drawText(titleX, m_display.s(18), kTitle, titleH, Colors::TEXT_PRIMARY);

        int titleW = m_display.getFont().measureTextWidth(kTitle, titleH);
        m_display.drawText(titleX + titleW + m_display.s(12), m_display.s(24), Core::kAppVersionTag, m_display.s(14), Colors::TEXT_MUTED);

        // Indicador discreto de status à direita com halo pulsante quando conectado
        bool connected = m_client.isConfigured();
        u32 txtCol = connected ? Colors::SUCCESS_TEXT : Colors::ERROR;
        std::string_view statusLbl = connected ? "Conectado" : "Desconectado";

        int statusH = m_display.s(17);
        int statusW = m_display.getFont().measureTextWidth(statusLbl, statusH);
        int dotR = m_display.s(5);
        int rightEdge = dispW - m_display.s(36);
        int textX = rightEdge - statusW;
        int dotX = textX - m_display.s(14) - dotR;

        if (drawDynamicDot) {
            m_display.drawPulsingStatusDot(dotX, m_display.s(32), dotR, connected);
        }
        m_display.drawText(textX, m_display.s(22), statusLbl, statusH, txtCol);

        // Divisor sutil 1px
        m_display.drawRect(marginX, headerH - m_display.sMin1(1), dispW - 2 * marginX, m_display.sMin1(1), Colors::DIVIDER);
    }

    void ScreenMain::renderLeftStatus() {
        int dispH = static_cast<int>(m_display.getHeight());
        int panelX = m_display.s(30);
        int panelY = m_display.s(82);
        int panelW = m_display.s(354);
        int footerH = m_display.s(56);
        int panelH = dispH - panelY - footerH - m_display.s(18);
        int radius = m_display.s(10);

        m_display.drawRoundedRect(panelX, panelY, panelW, panelH, radius, Colors::PANEL_BG);
        m_display.drawRoundedRectOutline(panelX, panelY, panelW, panelH, radius, m_display.sMin1(1), Colors::DIVIDER);

        int padX = m_display.s(22);
        int innerW = panelW - 2 * padX;
        int curY = panelY + m_display.s(22);

        m_display.drawText(panelX + padX, curY, "Resumo da Conta", m_display.s(18), Colors::TEXT_PRIMARY);
        curY += m_display.s(32);
        m_display.drawRect(panelX + padX, curY, innerW, m_display.sMin1(1), Colors::DIVIDER);
        curY += m_display.s(18);

        // 1. Perfil Ativo com badge circular UserAvatar
        int avatarR = m_display.s(16);
        int avatarCx = panelX + padX + avatarR;
        int avatarCy = curY + m_display.s(22);
        m_display.drawAACircle(static_cast<float>(avatarCx), static_cast<float>(avatarCy), static_cast<float>(avatarR), Colors::CARD_IDLE);
        m_display.drawAARing(static_cast<float>(avatarCx), static_cast<float>(avatarCy), static_cast<float>(avatarR), static_cast<float>(m_display.sMin1(1)), Colors::DIVIDER);
        Icons::drawUserAvatar(m_display, avatarCx, avatarCy, m_display.s(18), Colors::CYAN_BASE);

        int profTextX = panelX + padX + avatarR * 2 + m_display.s(12);
        int profMaxW = panelX + panelW - padX - profTextX;
        m_display.drawText(profTextX, curY + m_display.s(2), "Perfil Ativo", m_display.s(13), Colors::TEXT_MUTED);
        m_display.drawTextTruncated(profTextX, curY + m_display.s(21), m_profileLabel, m_display.s(17), profMaxW, Colors::TEXT_PRIMARY);
        curY += m_display.s(64);

        int microSize = m_display.s(14);
        int labelIndent = m_display.s(22);
        auto drawMetaField = [&](auto&& drawIconFn, std::string_view label, std::string_view value, u32 iconColor, u32 valColor) {
            drawIconFn(m_display, panelX + padX + microSize / 2, curY + m_display.s(8), microSize, iconColor);
            m_display.drawText(panelX + padX + labelIndent, curY, label, m_display.s(13), Colors::TEXT_MUTED);
            curY += m_display.s(20);
            m_display.drawTextTruncated(panelX + padX, curY, value, m_display.s(17), innerW, valColor);
            curY += m_display.s(46);
        };

        // 2. Pasta no Drive
        const std::string& folder = m_client.getFolderName();
        drawMetaField(
            [](Display& d, int cx, int cy, int sz, u32 col) { Icons::drawFolder(d, cx, cy, sz, col); },
            "Pasta no Drive",
            folder.empty() ? "Switch Saves" : folder,
            Colors::CYAN_BASE,
            Colors::CYAN_BASE
        );

        // 3. Status da Sincronia
        bool configured = m_client.isConfigured();
        std::string_view syncStateText = "Conta não vinculada";
        u32 syncStateCol = Colors::WARNING;
        if (m_engine.isRunning()) {
            syncStateText = "Sincronizando...";
            syncStateCol = Colors::CYAN_BRIGHT;
        } else if (configured) {
            syncStateText = "Pronto para sincronizar";
            syncStateCol = Colors::SUCCESS_TEXT;
        }
        drawMetaField(
            [](Display& d, int cx, int cy, int sz, u32 col) { Icons::drawCloudCheck(d, cx, cy, sz, col); },
            "Status da Sincronia",
            syncStateText,
            syncStateCol,
            syncStateCol
        );

        // 4. Último Backup
        std::string backupStr = Utils::TimeUtil::formatUtcDateTime(m_lastBackupTime);
        drawMetaField(
            [](Display& d, int cx, int cy, int sz, u32 col) { Icons::drawClock(d, cx, cy, sz, col); },
            "Último Backup",
            backupStr,
            Colors::TEXT_MUTED,
            Colors::TEXT_SECONDARY
        );

        // 5. Jogos Detectados
        char countBuf[64];
        if (m_detectedGames.size() == 1) {
            std::snprintf(countBuf, sizeof(countBuf), "1 título");
        } else {
            std::snprintf(countBuf, sizeof(countBuf), "%zu títulos", m_detectedGames.size());
        }
        drawMetaField(
            [](Display& d, int cx, int cy, int sz, u32 col) { Icons::drawGamepad(d, cx, cy, sz, col, Colors::PANEL_BG); },
            "Jogos Detectados",
            countBuf,
            Colors::TEXT_MUTED,
            Colors::TEXT_PRIMARY
        );

        // Rodapé interno discreto
        int hintDivY = panelY + panelH - m_display.s(44);
        m_display.drawRect(panelX + padX, hintDivY, innerW, m_display.sMin1(1), Colors::DIVIDER);
        m_display.drawTextTruncated(
            panelX + padX,
            hintDivY + m_display.s(13),
            "[-] Configurações   (Y) Conta Google",
            m_display.s(13),
            innerW,
            Colors::TEXT_MUTED
        );
    }

    void ScreenMain::renderActionCard(
        const Rect& bounds,
        int cardId,
        const char* title,
        const char* line1,
        const char* line2,
        bool dimmed,
        bool focused
    ) {
        int radius = m_display.s(10);
        m_display.drawElevatedSurface(
            bounds.x, bounds.y, bounds.w, bounds.h,
            radius, focused, dimmed, m_pressFlash.alphaFor(cardId)
        );

        u32 accentCol = dimmed ? Colors::TEXT_MUTED : (cardId == 0 ? Colors::ACTION_CLOUD : Colors::SUCCESS_ICON);

        // Marca d'água geométrica discreta (5.5% opacidade) recortada no interior do card
        {
            Display::ScopedRoundedClip clip(m_display, bounds, radius);
            int wmSize = m_display.s(132);
            int wmCx = bounds.x + bounds.w - m_display.s(36);
            int wmCy = bounds.y + bounds.h - m_display.s(26);
            u32 wmColor = withAlpha(accentCol, 14);
            if (cardId == 0) {
                Icons::drawCloudUpload(m_display, wmCx, wmCy, wmSize, wmColor);
            } else {
                Icons::drawCloudDownload(m_display, wmCx, wmCy, wmSize, wmColor);
            }
        }

        int padX = m_display.s(22);
        int padY = m_display.s(20);
        int iconBox = m_display.s(48);
        int iconBoxR = m_display.s(10);
        int iconCx = bounds.x + padX + iconBox / 2;
        int iconCy = bounds.y + padY + iconBox / 2;

        m_display.drawRoundedRect(bounds.x + padX, bounds.y + padY, iconBox, iconBox, iconBoxR, Colors::PANEL_BG);
        m_display.drawAARoundedBoxOutline(
            static_cast<float>(bounds.x + padX),
            static_cast<float>(bounds.y + padY),
            static_cast<float>(iconBox),
            static_cast<float>(iconBox),
            static_cast<float>(iconBoxR),
            static_cast<float>(m_display.sMin1(1)),
            withAlpha(accentCol, dimmed ? 48 : 96)
        );

        if (cardId == 0) {
            Icons::drawCloudUpload(m_display, iconCx, iconCy, m_display.s(28), accentCol, Colors::PANEL_BG);
        } else {
            Icons::drawCloudDownload(m_display, iconCx, iconCy, m_display.s(28), accentCol, Colors::PANEL_BG);
        }

        int textW = bounds.w - 2 * padX;
        int textY = bounds.y + padY + iconBox + m_display.s(18);
        u32 titleCol = dimmed ? Colors::TEXT_SECONDARY : Colors::TEXT_PRIMARY;
        u32 subCol = dimmed ? Colors::TEXT_MUTED : Colors::TEXT_SECONDARY;

        m_display.drawTextTruncated(bounds.x + padX, textY, title, m_display.s(21), textW, titleCol);
        textY += m_display.s(30);
        m_display.drawTextTruncated(bounds.x + padX, textY, line1, m_display.s(14), textW, subCol);
        if (line2 && line2[0] != '\0' && bounds.h >= m_display.s(190)) {
            textY += m_display.s(20);
            m_display.drawTextTruncated(bounds.x + padX, textY, line2, m_display.s(14), textW, subCol);
        }

        if (dimmed) {
            int warnY = bounds.y + bounds.h - m_display.s(30);
            int wIconSz = m_display.s(14);
            Icons::drawWarningTriangle(m_display, bounds.x + padX + wIconSz / 2, warnY + m_display.s(8), wIconSz, Colors::WARNING);
            m_display.drawTextTruncated(bounds.x + padX + m_display.s(20), warnY, "Requer conta vinculada", m_display.s(13), textW - m_display.s(20), Colors::WARNING);
        }
    }

    void ScreenMain::renderShowcaseCard(const Rect& bounds, bool configured, bool focused) {
        int radius = m_display.s(10);
        m_display.drawElevatedSurface(
            bounds.x, bounds.y, bounds.w, bounds.h,
            radius, focused, false, m_pressFlash.alphaFor(2)
        );

        int padX = m_display.s(24);
        int titleY = bounds.y + m_display.s(20);
        int innerW = bounds.w - 2 * padX;

        char countLabel[64];
        if (m_detectedGames.size() == 1) {
            std::snprintf(countLabel, sizeof(countLabel), "1 título no console");
        } else {
            std::snprintf(countLabel, sizeof(countLabel), "%zu títulos no console", m_detectedGames.size());
        }
        int countH = m_display.s(15);
        int countW = m_display.getFont().measureTextWidth(countLabel, countH);
        int gpSize = m_display.s(16);
        int gpGap = m_display.s(8);
        int rightBlockW = gpSize + gpGap + countW;

        m_display.drawTextTruncated(bounds.x + padX, titleY, "Gerenciar por Jogo", m_display.s(22), innerW - rightBlockW - m_display.s(16), Colors::TEXT_PRIMARY);
        int countTextX = bounds.x + bounds.w - padX - countW;
        Icons::drawGamepad(m_display, countTextX - gpGap - gpSize / 2, titleY + m_display.s(13), gpSize, Colors::TEXT_MUTED, focused ? Colors::CARD_FOCUS : Colors::CARD_IDLE);
        m_display.drawText(countTextX, titleY + m_display.s(5), countLabel, countH, Colors::TEXT_MUTED);

        int subY = titleY + m_display.s(29);
        m_display.drawTextTruncated(
            bounds.x + padX,
            subY,
            "Enviar backup individual ou consultar histórico por título",
            m_display.s(14),
            innerW,
            Colors::TEXT_SECONDARY
        );

        int stripY = subY + m_display.s(30);
        int availStripH = (bounds.y + bounds.h - m_display.s(18)) - stripY;
        int targetThumb = configured ? m_display.s(82) : m_display.s(66);
        int thumbSize = std::clamp(availStripH, m_display.s(48), targetThumb);
        int thumbGap = m_display.s(14);
        int thumbRadius = m_display.s(8);

        if (m_detectedGames.empty()) {
            int emptyH = std::max(m_display.s(52), thumbSize);
            m_display.drawRoundedRect(bounds.x + padX, stripY, innerW, emptyH, thumbRadius, Colors::PANEL_BG);
            m_display.drawRoundedRectOutline(bounds.x + padX, stripY, innerW, emptyH, thumbRadius, m_display.sMin1(1), Colors::DIVIDER);
            static constexpr std::string_view kEmptyMsg = "Nenhum save de jogo detectado no console";
            int msgH = m_display.s(15);
            int msgW = m_display.getFont().measureTextWidth(kEmptyMsg, msgH);
            m_display.drawTextTruncated(
                bounds.x + padX + std::max(m_display.s(12), (innerW - msgW) / 2),
                stripY + (emptyH - msgH) / 2,
                kEmptyMsg,
                msgH,
                innerW - m_display.s(24),
                Colors::TEXT_MUTED
            );
        } else {
            int maxSlots = std::clamp((innerW + thumbGap) / (thumbSize + thumbGap), 1, 6);
            size_t totalGames = m_detectedGames.size();
            bool hasOverflow = (totalGames > static_cast<size_t>(maxSlots));
            size_t iconCount = hasOverflow ? static_cast<size_t>(maxSlots - 1) : totalGames;

            int curX = bounds.x + padX;
            for (size_t i = 0; i < iconCount; ++i) {
                u64 tid = m_detectedGames[i].titleId;
                const auto& meta = m_textures.getGameMetadata(tid);

                if (meta.icon.valid && !meta.icon.pixels.empty()) {
                    m_display.drawRoundedTexture(
                        curX, stripY, thumbSize, thumbSize, thumbRadius,
                        meta.icon.pixels.data(), meta.icon.width, meta.icon.height
                    );
                } else {
                    m_display.drawRoundedRect(curX, stripY, thumbSize, thumbSize, thumbRadius, Colors::PANEL_BG);
                    Icons::drawGamepad(m_display, curX + thumbSize / 2, stripY + thumbSize / 2, (thumbSize * 50) / 100, Colors::TEXT_SECONDARY, Colors::PANEL_BG);
                }
                m_display.drawRoundedRectOutline(curX, stripY, thumbSize, thumbSize, thumbRadius, m_display.sMin1(1), Colors::DIVIDER);
                curX += thumbSize + thumbGap;
            }

            if (hasOverflow) {
                size_t remaining = totalGames - iconCount;
                char moreBuf[32];
                std::snprintf(moreBuf, sizeof(moreBuf), "+%zu", remaining);

                m_display.drawRoundedRect(curX, stripY, thumbSize, thumbSize, thumbRadius, Colors::CARD_DIMMED);
                m_display.drawRoundedRectOutline(curX, stripY, thumbSize, thumbSize, thumbRadius, m_display.sMin1(1), withAlpha(Colors::CYAN_BASE, 90));

                int moreH = m_display.s(20);
                int moreW = m_display.getFont().measureTextWidth(moreBuf, moreH);
                int subH = m_display.s(11);
                int subW = m_display.getFont().measureTextWidth("mais", subH);
                m_display.drawText(
                    curX + (thumbSize - moreW) / 2,
                    stripY + (thumbSize / 2) - moreH + m_display.s(4),
                    moreBuf,
                    moreH,
                    Colors::CYAN_BASE
                );
                m_display.drawText(
                    curX + (thumbSize - subW) / 2,
                    stripY + (thumbSize / 2) + m_display.s(6),
                    "mais",
                    subH,
                    Colors::TEXT_MUTED
                );
            }
        }
    }

    void ScreenMain::renderRightBentoStatic() {
        bool configured = m_client.isConfigured();
        BentoLayout layout = computeBentoLayout(configured);

        if (layout.hasLinkBanner) {
            bool bannerFocused = (m_selectedCard == 3);
            int radius = m_display.s(10);
            m_display.drawElevatedSurface(
                layout.linkBanner.x, layout.linkBanner.y, layout.linkBanner.w, layout.linkBanner.h,
                radius, bannerFocused, false, m_pressFlash.alphaFor(3)
            );

            int padX = m_display.s(22);
            int iconBox = m_display.s(54);
            int iconX = layout.linkBanner.x + padX;
            int iconY = layout.linkBanner.y + (layout.linkBanner.h - iconBox) / 2;
            m_display.drawRoundedRect(iconX, iconY, iconBox, iconBox, m_display.s(10), Colors::PANEL_BG);
            m_display.drawAARoundedBoxOutline(
                static_cast<float>(iconX), static_cast<float>(iconY),
                static_cast<float>(iconBox), static_cast<float>(iconBox),
                static_cast<float>(m_display.s(10)), static_cast<float>(m_display.sMin1(1)),
                withAlpha(Colors::CYAN_BASE, 96)
            );
            Icons::drawGoogleDrive(m_display, iconX + iconBox / 2, iconY + iconBox / 2, m_display.s(28));

            int pillW = m_display.s(126);
            int pillH = m_display.s(38);
            int pillX = layout.linkBanner.x + layout.linkBanner.w - padX - pillW;
            int pillY = layout.linkBanner.y + (layout.linkBanner.h - pillH) / 2;
            m_display.drawRoundedRect(pillX, pillY, pillW, pillH, m_display.s(8), bannerFocused ? Colors::CYAN_BASE : Colors::PANEL_BG);
            int pH = m_display.s(15);
            int pW = m_display.getFont().measureTextWidth("Vincular", pH);
            int chevSz = m_display.s(14);
            int totW = pW + m_display.s(6) + chevSz;
            int lblX = pillX + (pillW - totW) / 2;
            u32 pillFg = bannerFocused ? Colors::TEXT_DARK : Colors::CYAN_BASE;
            m_display.drawText(lblX, pillY + (pillH - pH) / 2 - m_display.sMin1(1), "Vincular", pH, pillFg);
            Icons::drawChevronRight(m_display, lblX + pW + m_display.s(6) + chevSz / 2, pillY + pillH / 2, chevSz, pillFg);

            int textX = iconX + iconBox + m_display.s(18);
            int textW = pillX - textX - m_display.s(16);
            m_display.drawTextTruncated(textX, layout.linkBanner.y + m_display.s(28), "Vincular Conta Google", m_display.s(22), textW, Colors::TEXT_PRIMARY);
            m_display.drawTextTruncated(textX, layout.linkBanner.y + m_display.s(62), "Autenticar via código em google.com/device", m_display.s(15), textW, Colors::TEXT_SECONDARY);
        }

        renderActionCard(
            layout.backupCard,
            0,
            "Backup Completo",
            "Envia todos os saves locais",
            "do perfil ativo para o Drive",
            !configured,
            m_selectedCard == 0
        );

        renderActionCard(
            layout.restoreCard,
            1,
            "Restaurar da Nuvem",
            "Baixa saves mais recentes da nuvem",
            "",
            !configured,
            m_selectedCard == 1
        );

        renderShowcaseCard(layout.manageCard, configured, m_selectedCard == 2);
    }

    void ScreenMain::renderFooter() {
        static constexpr FooterPrompt kPrompts[] = {
            {"+", "Sair", static_cast<int>(MainTouchAction::EXIT_APP)},
            {"-", "Configurações", static_cast<int>(MainTouchAction::OPEN_SETTINGS)},
            {"Y", "Conta Google", static_cast<int>(MainTouchAction::OPEN_OAUTH)},
            {"X", "Guia & Ajuda", static_cast<int>(MainTouchAction::OPEN_HELP)},
            {"A", "Confirmar", static_cast<int>(MainTouchAction::ACTIVATE_CARD)}
        };
        m_footerHitCount = sizeof(kPrompts) / sizeof(kPrompts[0]);
        m_display.renderFooterBar(kPrompts, m_footerHitCount, m_footerHits.data(), m_footerHits.size());
    }

    void ScreenMain::renderStatic() {
        ensureFocusConsistent();
        m_display.drawRect(0, 0, static_cast<int>(m_display.getWidth()), static_cast<int>(m_display.getHeight()), Colors::CANVAS_BG);
        renderHeader(false);
        renderLeftStatus();
        renderRightBentoStatic();
        renderFooter();
    }

    void ScreenMain::renderDynamic() {
        ensureFocusConsistent();
        bool connected = m_client.isConfigured();
        int dispW = static_cast<int>(m_display.getWidth());
        std::string_view statusLbl = connected ? "Conectado" : "Desconectado";
        int statusH = m_display.s(17);
        int statusW = m_display.getFont().measureTextWidth(statusLbl, statusH);
        int dotR = m_display.s(5);
        int rightEdge = dispW - m_display.s(36);
        int textX = rightEdge - statusW;
        int dotX = textX - m_display.s(14) - dotR;
        m_display.drawPulsingStatusDot(dotX, m_display.s(32), dotR, connected);

        BentoLayout layout = computeBentoLayout(connected);
        Rect targetRect = layout.backupCard;
        if (m_selectedCard == 1) targetRect = layout.restoreCard;
        else if (m_selectedCard == 2) targetRect = layout.manageCard;
        else if (m_selectedCard == 3 && layout.hasLinkBanner) targetRect = layout.linkBanner;

        Rect focusRect = m_focusLerp.update(targetRect);
        m_display.drawFocusBorder(focusRect.x, focusRect.y, focusRect.w, focusRect.h, m_display.s(10));
        m_pressFlash.tick();
    }

    void ScreenMain::render() {
        renderStatic();
        renderDynamic();
    }

} // namespace UI
