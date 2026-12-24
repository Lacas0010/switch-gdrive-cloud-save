#include "screen_select.hpp"
#include "icons.hpp"
#include "../utils/time_util.hpp"
#include <algorithm>
#include <cstdio>

namespace UI {

    ScreenSelect::ScreenSelect(
        Display& display,
        TextureCache& textures,
        Storage::SaveManager& saveManager,
        Network::DriveClient& client
    ) : m_display(display),
        m_textures(textures),
        m_saveManager(saveManager),
        m_client(client),
        m_selectedIndex(0),
        m_scrollOffset(0),
        m_footerHitCount(0) {
        refreshGames();
    }

    void ScreenSelect::refreshGames() {
        AccountUid uid{};
        Storage::SaveManager::getActiveAccount(uid);
        m_games = m_saveManager.listAvailableSaves(uid);
        if (m_selectedIndex >= static_cast<int>(m_games.size())) {
            m_selectedIndex = std::max(0, static_cast<int>(m_games.size()) - 1);
        }
        if (m_scrollOffset > m_selectedIndex) {
            m_scrollOffset = m_selectedIndex;
        }
        ++m_dataRevision;
        m_focusLerp.reset();
    }

    uint64_t ScreenSelect::getStaticStateKey() const noexcept {
        uint64_t h = 14695981039346656037ULL;
        h = fnv1aMix(h, static_cast<uint64_t>(m_games.size()));
        h = fnv1aMix(h, static_cast<uint64_t>(m_selectedIndex));
        h = fnv1aMix(h, static_cast<uint64_t>(m_scrollOffset));
        h = fnv1aMix(h, m_dataRevision);
        u8 activeFlash = (m_pressFlash.framesLeft > 0) ? m_pressFlash.alphaFor(m_pressFlash.targetId) : 0;
        h = fnv1aMix(h, (static_cast<uint64_t>(m_pressFlash.targetId) << 8) | static_cast<uint64_t>(activeFlash));
        return h;
    }

    Storage::SaveKey ScreenSelect::getSelectedKey() const noexcept {
        if (m_selectedIndex >= 0 && m_selectedIndex < static_cast<int>(m_games.size())) {
            return m_games[static_cast<size_t>(m_selectedIndex)].key();
        }
        return {};
    }

    void ScreenSelect::handleInput(u64 kDown) {
#ifdef __SWITCH__
        if (m_games.empty()) return;

        static constexpr int kMaxVisible = 5;
        if (kDown & (HidNpadButton_Down | HidNpadButton_StickLDown)) {
            if (m_selectedIndex + 1 < static_cast<int>(m_games.size())) {
                m_selectedIndex++;
                if (m_selectedIndex - m_scrollOffset >= kMaxVisible) {
                    m_scrollOffset++;
                }
            }
        } else if (kDown & (HidNpadButton_Up | HidNpadButton_StickLUp)) {
            if (m_selectedIndex > 0) {
                m_selectedIndex--;
                if (m_selectedIndex < m_scrollOffset) {
                    m_scrollOffset--;
                }
            }
        }
#else
        (void)kDown;
#endif
    }

    SelectTouchAction ScreenSelect::handleTouch(const TouchEvent& touch) {
        if (!touch.tapped) return SelectTouchAction::NONE;

        for (size_t i = 0; i < m_footerHitCount; ++i) {
            if (m_footerHits[i].bounds.contains(touch.x, touch.y)) {
                return static_cast<SelectTouchAction>(m_footerHits[i].actionId);
            }
        }

        if (m_games.empty()) return SelectTouchAction::NONE;

        int dispW = static_cast<int>(m_display.getWidth());
        int dispH = static_cast<int>(m_display.getHeight());
        int footerY = dispH - m_display.s(56);
        static constexpr int kMaxVisible = 5;
        bool hasScroll = (static_cast<int>(m_games.size()) > kMaxVisible);

        if (hasScroll) {
            int scrollX = dispW - m_display.s(76);
            Rect upRect{scrollX, m_display.s(82), m_display.s(46), m_display.s(54)};
            Rect downRect{scrollX, footerY - m_display.s(72), m_display.s(46), m_display.s(54)};
            if (upRect.contains(touch.x, touch.y)) {
                if (m_scrollOffset > 0) m_scrollOffset--;
                if (m_selectedIndex > 0) m_selectedIndex--;
                return SelectTouchAction::NONE;
            }
            if (downRect.contains(touch.x, touch.y)) {
                if (m_selectedIndex + 1 < static_cast<int>(m_games.size())) m_selectedIndex++;
                if (m_scrollOffset + kMaxVisible < static_cast<int>(m_games.size())) m_scrollOffset++;
                return SelectTouchAction::NONE;
            }
        }

        int startX = m_display.s(30);
        int startY = m_display.s(82);
        int cardW = hasScroll ? (dispW - m_display.s(124)) : (dispW - 2 * startX);
        int cardH = m_display.s(94);
        int spacing = m_display.s(12);

        int endIndex = std::min(static_cast<int>(m_games.size()), m_scrollOffset + kMaxVisible);
        for (int i = m_scrollOffset; i < endIndex; ++i) {
            int y = startY + (i - m_scrollOffset) * (cardH + spacing);
            Rect cardRect{startX, y, cardW, cardH};
            if (cardRect.contains(touch.x, touch.y)) {
                int btnX = startX + cardW - m_display.s(174);
                bool hitSyncBtn = (touch.x >= btnX);
                bool wasSelected = (m_selectedIndex == i);
                m_selectedIndex = i;
                if (hitSyncBtn || wasSelected) {
                    m_pressFlash.trigger(i);
                    return SelectTouchAction::SYNC_SELECTED;
                }
                return SelectTouchAction::NONE;
            }
        }

        return SelectTouchAction::NONE;
    }

    void ScreenSelect::renderStatic() {
        int dispW = static_cast<int>(m_display.getWidth());
        int dispH = static_cast<int>(m_display.getHeight());
        int marginX = m_display.s(30);
        int headerH = m_display.s(64);
        int footerY = dispH - m_display.s(56);

        m_display.drawRect(0, 0, dispW, dispH, Colors::CANVAS_BG);

        // Cabeçalho Horizon OS
        m_display.drawRoundedRect(marginX, m_display.s(17), m_display.s(4), m_display.s(30), m_display.s(2), Colors::CYAN_BASE);
        m_display.drawText(marginX + m_display.s(14), m_display.s(18), "Gerenciar por Jogo", m_display.s(24), Colors::TEXT_PRIMARY);

        char countBuf[48];
        if (m_games.size() == 1) {
            std::snprintf(countBuf, sizeof(countBuf), "1 save detectado");
        } else {
            std::snprintf(countBuf, sizeof(countBuf), "%zu saves detectados", m_games.size());
        }
        int countH = m_display.s(16);
        int countW = m_display.getFont().measureTextWidth(countBuf, countH);
        int gpSize = m_display.s(16);
        int countX = dispW - m_display.s(36) - countW;
        Icons::drawGamepad(m_display, countX - m_display.s(8) - gpSize / 2, m_display.s(31), gpSize, Colors::TEXT_MUTED, Colors::CANVAS_BG);
        m_display.drawText(countX, m_display.s(23), countBuf, countH, Colors::TEXT_MUTED);
        m_display.drawRect(marginX, headerH - m_display.sMin1(1), dispW - 2 * marginX, m_display.sMin1(1), Colors::DIVIDER);

        static constexpr int kMaxVisible = 5;
        bool hasScroll = (static_cast<int>(m_games.size()) > kMaxVisible);
        int startX = marginX;
        int startY = m_display.s(82);
        int cardW = hasScroll ? (dispW - m_display.s(124)) : (dispW - 2 * marginX);
        int cardH = m_display.s(94);
        int spacing = m_display.s(12);
        int radius = m_display.s(10);

        if (m_games.empty()) {
            int emptyH = m_display.s(160);
            m_display.drawRoundedRect(startX, startY, dispW - 2 * marginX, emptyH, radius, Colors::PANEL_BG);
            m_display.drawRoundedRectOutline(startX, startY, dispW - 2 * marginX, emptyH, radius, m_display.sMin1(1), Colors::DIVIDER);
            m_display.drawText(startX + m_display.s(28), startY + m_display.s(54), "Nenhum save de jogo encontrado no console.", m_display.s(19), Colors::TEXT_PRIMARY);
            m_display.drawText(startX + m_display.s(28), startY + m_display.s(88), "Inicie um título ao menos uma vez ou utilize Restaurar da Nuvem.", m_display.s(15), Colors::TEXT_MUTED);
        } else {
            int endIndex = std::min(static_cast<int>(m_games.size()), m_scrollOffset + kMaxVisible);
            for (int i = m_scrollOffset; i < endIndex; ++i) {
                int y = startY + (i - m_scrollOffset) * (cardH + spacing);
                bool isSelected = (i == m_selectedIndex);

                m_display.drawElevatedSurface(startX, y, cardW, cardH, radius, isSelected, false, m_pressFlash.alphaFor(i));

                u64 tid = m_games[static_cast<size_t>(i)].titleId;
                const auto& meta = m_textures.getGameMetadata(tid);

                // Ícone oficial ns:app em proporção quadrada fiel
                int iconSize = m_display.s(64);
                int iconX = startX + m_display.s(15);
                int iconY = y + (cardH - iconSize) / 2;
                int iconRadius = m_display.s(8);

                if (meta.icon.valid && !meta.icon.pixels.empty()) {
                    m_display.drawRoundedTexture(iconX, iconY, iconSize, iconSize, iconRadius, meta.icon.pixels.data(), meta.icon.width, meta.icon.height);
                } else {
                    m_display.drawRoundedRect(iconX, iconY, iconSize, iconSize, iconRadius, Colors::PANEL_BG);
                    Icons::drawGamepad(m_display, iconX + iconSize / 2, iconY + iconSize / 2, m_display.s(30), Colors::TEXT_SECONDARY, Colors::PANEL_BG);
                }
                m_display.drawRoundedRectOutline(iconX, iconY, iconSize, iconSize, iconRadius, m_display.sMin1(1), Colors::DIVIDER);

                // Botão tátil [ CloudUpload Sincronizar ] à direita
                int btnW = m_display.s(156);
                int btnH = m_display.s(38);
                int btnX = startX + cardW - btnW - m_display.s(18);
                int btnY = y + (cardH - btnH) / 2;
                u32 btnBg = isSelected ? Colors::CYAN_BASE : Colors::PANEL_BG;
                u32 btnTxt = isSelected ? Colors::TEXT_DARK : Colors::CYAN_BASE;
                m_display.drawRoundedRect(btnX, btnY, btnW, btnH, m_display.s(8), btnBg);
                if (!isSelected) {
                    m_display.drawRoundedRectOutline(btnX, btnY, btnW, btnH, m_display.s(8), m_display.sMin1(1), Colors::DIVIDER);
                }

                int btnFontH = m_display.s(15);
                int icoSz = m_display.s(16);
                int icoGap = m_display.s(7);
                int lblW = m_display.getFont().measureTextWidth("Sincronizar", btnFontH);
                int totBtnW = icoSz + icoGap + lblW;
                int contentX = btnX + (btnW - totBtnW) / 2;
                Icons::drawCloudUpload(m_display, contentX + icoSz / 2, btnY + btnH / 2, icoSz, btnTxt, btnBg);
                m_display.drawText(contentX + icoSz + icoGap, btnY + (btnH - btnFontH) / 2 - m_display.sMin1(1), "Sincronizar", btnFontH, btnTxt);

                // Título e metadados com ícone Clock (sem ponto separador ASCII)
                int textX = iconX + iconSize + m_display.s(18);
                int textMaxW = std::max(m_display.s(80), btnX - textX - m_display.s(18));
                const std::string title = m_games[static_cast<size_t>(i)].isDeviceSave ? meta.name + " (save do console)" : meta.name;
                m_display.drawTextTruncated(textX, y + m_display.s(18), title, m_display.s(19), textMaxW, Colors::TEXT_PRIMARY);

                std::string verText = "Versão " + meta.version;
                int subY = y + m_display.s(50);
                int subH = m_display.s(14);
                m_display.drawText(textX, subY, verText, subH, Colors::TEXT_SECONDARY);
                int verW = m_display.getFont().measureTextWidth(verText, subH);

                int clockX = textX + verW + m_display.s(18);
                int clockSz = m_display.s(14);
                Icons::drawClock(m_display, clockX + clockSz / 2, subY + m_display.s(8), clockSz, Colors::TEXT_MUTED);

                std::time_t ts = m_games[static_cast<size_t>(i)].lastBackup;
                std::string tsStr = "Último Backup: " + (ts > 0 ? Utils::TimeUtil::formatUtcDateTime(ts) : std::string("nunca"));
                int dateX = clockX + clockSz + m_display.s(7);
                m_display.drawTextTruncated(dateX, subY, tsStr, subH, std::max(m_display.s(40), textX + textMaxW - dateX), Colors::TEXT_SECONDARY);
            }

            if (hasScroll) {
                int scrollX = dispW - m_display.s(76);
                int btnW = m_display.s(46);
                int btnH = m_display.s(54);
                bool canUp = (m_scrollOffset > 0);
                bool canDown = (m_scrollOffset + kMaxVisible < static_cast<int>(m_games.size()));

                m_display.drawRoundedRect(scrollX, startY, btnW, btnH, m_display.s(8), canUp ? Colors::CARD_IDLE : Colors::PANEL_BG);
                m_display.drawRoundedRectOutline(scrollX, startY, btnW, btnH, m_display.s(8), m_display.sMin1(1), Colors::DIVIDER);
                Icons::drawChevronUp(m_display, scrollX + btnW / 2, startY + btnH / 2, m_display.s(22), canUp ? Colors::CYAN_BASE : Colors::TEXT_MUTED);

                int downY = footerY - m_display.s(72);
                m_display.drawRoundedRect(scrollX, downY, btnW, btnH, m_display.s(8), canDown ? Colors::CARD_IDLE : Colors::PANEL_BG);
                m_display.drawRoundedRectOutline(scrollX, downY, btnW, btnH, m_display.s(8), m_display.sMin1(1), Colors::DIVIDER);
                Icons::drawChevronDown(m_display, scrollX + btnW / 2, downY + btnH / 2, m_display.s(22), canDown ? Colors::CYAN_BASE : Colors::TEXT_MUTED);
            }
        }

        static constexpr FooterPrompt kPrompts[] = {
            {"B", "Voltar", static_cast<int>(SelectTouchAction::BACK)},
            {"X", "Histórico", static_cast<int>(SelectTouchAction::OPEN_HISTORY)},
            {"A", "Sincronizar", static_cast<int>(SelectTouchAction::SYNC_SELECTED)}
        };
        m_footerHitCount = sizeof(kPrompts) / sizeof(kPrompts[0]);
        m_display.renderFooterBar(kPrompts, m_footerHitCount, m_footerHits.data(), m_footerHits.size());
    }

    void ScreenSelect::renderDynamic() {
        static constexpr int kMaxVisible = 5;
        if (!m_games.empty()) {
            int dispW = static_cast<int>(m_display.getWidth());
            int marginX = m_display.s(30);
            bool hasScroll = (static_cast<int>(m_games.size()) > kMaxVisible);
            int startX = marginX;
            int startY = m_display.s(82);
            int cardW = hasScroll ? (dispW - m_display.s(124)) : (dispW - 2 * marginX);
            int cardH = m_display.s(94);
            int spacing = m_display.s(12);
            int radius = m_display.s(10);

            int endIndex = std::min(static_cast<int>(m_games.size()), m_scrollOffset + kMaxVisible);
            if (m_selectedIndex >= m_scrollOffset && m_selectedIndex < endIndex) {
                int y = startY + (m_selectedIndex - m_scrollOffset) * (cardH + spacing);
                Rect targetFocusRect{startX, y, cardW, cardH};
                Rect lerped = m_focusLerp.update(targetFocusRect);
                m_display.drawFocusBorder(lerped.x, lerped.y, lerped.w, lerped.h, radius);
            }
        }
        m_pressFlash.tick();
    }

    void ScreenSelect::render() {
        renderStatic();
        renderDynamic();
    }

} // namespace UI
