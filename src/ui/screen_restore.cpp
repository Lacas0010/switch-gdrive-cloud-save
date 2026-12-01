#include "screen_restore.hpp"
#include "../utils/time_util.hpp"
#include <algorithm>
#include <cstdio>
#include <unordered_map>

namespace UI {

    ScreenRestore::ScreenRestore(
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
        m_preferredTitleId(0),
        m_loading(false),
        m_cancelFetch(false),
        m_footerHitCount(0) {}

    ScreenRestore::~ScreenRestore() {
        m_cancelFetch.store(true, std::memory_order_relaxed);
        if (m_fetchThread.joinable()) {
            m_fetchThread.join();
        }
    }

    void ScreenRestore::setPreferredTitleId(u64 titleId) noexcept {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_preferredTitleId = titleId;
    }

    void ScreenRestore::poll() {
        if (!m_loading.load(std::memory_order_relaxed) && m_fetchThread.joinable()) {
            m_fetchThread.join();
        }
    }

    void ScreenRestore::refreshAsync() {
        if (m_loading.load(std::memory_order_relaxed)) return;
        poll();

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_errorMessage.clear();
        }

        m_cancelFetch.store(false, std::memory_order_relaxed);
        m_loading.store(true, std::memory_order_relaxed);
        m_fetchThread = std::thread(&ScreenRestore::fetchWorker, this);
    }

    void ScreenRestore::fetchWorker() {
        std::string err;
        std::vector<Network::DriveFileInfo> driveFiles = m_client.listDriveSaves(&err, &m_cancelFetch);

        AccountUid uid{};
        Storage::SaveManager::getActiveAccount(uid);
        std::vector<Storage::GameSaveInfo> localSaves = m_saveManager.listAvailableSaves(uid);
        std::unordered_map<u64, Storage::GameSaveInfo> localMap;
        for (const auto& ls : localSaves) {
            localMap[ls.titleId] = ls;
        }

        std::vector<RestoreCandidate> built;
        built.reserve(driveFiles.size());

        for (const auto& df : driveFiles) {
            if (m_cancelFetch.load(std::memory_order_relaxed)) break;
            if (df.titleId == 0) continue;

            RestoreCandidate cand;
            cand.driveFile = df;

            auto it = localMap.find(df.titleId);
            if (it != localMap.end()) {
                cand.hasLocalSave = true;
                size_t realBytes = 0;
                std::time_t realTs = 0;
                if (m_saveManager.getLocalSaveStats(df.titleId, uid, realBytes, realTs)) {
                    cand.localSizeBytes = realBytes;
                    cand.localModifiedTime = realTs;
                } else {
                    cand.localSizeBytes = it->second.sizeBytes;
                    cand.localModifiedTime = it->second.lastModified;
                }
            }

            built.push_back(std::move(cand));
        }

        std::sort(built.begin(), built.end(), [](const RestoreCandidate& a, const RestoreCandidate& b) {
            return a.driveFile.modifiedTime > b.driveFile.modifiedTime;
        });

        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_candidates = std::move(built);
            if (!err.empty() && m_candidates.empty()) {
                m_errorMessage = err;
            }

            static constexpr int kMaxVisible = 5;
            if (m_preferredTitleId != 0) {
                for (size_t i = 0; i < m_candidates.size(); ++i) {
                    if (m_candidates[i].driveFile.titleId == m_preferredTitleId) {
                        m_selectedIndex = static_cast<int>(i);
                        if (m_selectedIndex >= kMaxVisible) {
                            m_scrollOffset = m_selectedIndex - kMaxVisible + 1;
                        } else {
                            m_scrollOffset = 0;
                        }
                        break;
                    }
                }
                m_preferredTitleId = 0;
            }

            if (m_selectedIndex >= static_cast<int>(m_candidates.size())) {
                m_selectedIndex = std::max(0, static_cast<int>(m_candidates.size()) - 1);
            }
            if (m_scrollOffset > m_selectedIndex) {
                m_scrollOffset = m_selectedIndex;
            }
        }

        m_loading.store(false, std::memory_order_relaxed);
    }

    std::string ScreenRestore::formatSize(size_t bytes) {
        char buf[32];
        if (bytes == 0) {
            return "0 B";
        } else if (bytes < 1024) {
            std::snprintf(buf, sizeof(buf), "%zu B", bytes);
        } else if (bytes < 1024 * 1024) {
            std::snprintf(buf, sizeof(buf), "%.1f KB", static_cast<double>(bytes) / 1024.0);
        } else {
            std::snprintf(buf, sizeof(buf), "%.2f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
        }
        return std::string(buf);
    }

    bool ScreenRestore::hasSelectedCandidate() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_selectedIndex >= 0 && m_selectedIndex < static_cast<int>(m_candidates.size());
    }

    RestoreCandidate ScreenRestore::getSelectedCandidate() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_selectedIndex >= 0 && m_selectedIndex < static_cast<int>(m_candidates.size())) {
            return m_candidates[static_cast<size_t>(m_selectedIndex)];
        }
        return RestoreCandidate{};
    }

    void ScreenRestore::handleInput(u64 kDown) {
#ifdef __SWITCH__
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_candidates.empty()) return;

        static constexpr int kMaxVisible = 5;
        if (kDown & (HidNpadButton_Down | HidNpadButton_StickLDown)) {
            if (m_selectedIndex + 1 < static_cast<int>(m_candidates.size())) {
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

    RestoreTouchAction ScreenRestore::handleTouch(const TouchEvent& touch) {
        if (!touch.tapped) return RestoreTouchAction::NONE;

        for (size_t i = 0; i < m_footerHitCount; ++i) {
            if (m_footerHits[i].bounds.contains(touch.x, touch.y)) {
                return static_cast<RestoreTouchAction>(m_footerHits[i].actionId);
            }
        }

        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_candidates.empty()) return RestoreTouchAction::NONE;

        int dispW = static_cast<int>(m_display.getWidth());
        int dispH = static_cast<int>(m_display.getHeight());
        int footerY = dispH - m_display.s(56);
        static constexpr int kMaxVisible = 5;
        bool hasScroll = (static_cast<int>(m_candidates.size()) > kMaxVisible);

        if (hasScroll) {
            int scrollX = dispW - m_display.s(76);
            Rect upRect{scrollX, m_display.s(82), m_display.s(46), m_display.s(54)};
            Rect downRect{scrollX, footerY - m_display.s(72), m_display.s(46), m_display.s(54)};
            if (upRect.contains(touch.x, touch.y)) {
                if (m_scrollOffset > 0) m_scrollOffset--;
                if (m_selectedIndex > 0) m_selectedIndex--;
                return RestoreTouchAction::NONE;
            }
            if (downRect.contains(touch.x, touch.y)) {
                if (m_selectedIndex + 1 < static_cast<int>(m_candidates.size())) m_selectedIndex++;
                if (m_scrollOffset + kMaxVisible < static_cast<int>(m_candidates.size())) m_scrollOffset++;
                return RestoreTouchAction::NONE;
            }
        }

        int startX = m_display.s(30);
        int startY = m_display.s(82);
        int cardW = hasScroll ? (dispW - m_display.s(124)) : (dispW - 2 * startX);
        int cardH = m_display.s(98);
        int spacing = m_display.s(12);

        int endIndex = std::min(static_cast<int>(m_candidates.size()), m_scrollOffset + kMaxVisible);
        for (int i = m_scrollOffset; i < endIndex; ++i) {
            int y = startY + (i - m_scrollOffset) * (cardH + spacing);
            Rect cardRect{startX, y, cardW, cardH};
            if (cardRect.contains(touch.x, touch.y)) {
                int btnX = startX + cardW - m_display.s(164);
                bool hitRestoreBtn = (touch.x >= btnX);
                bool wasAlreadySelected = (m_selectedIndex == i);
                m_selectedIndex = i;
                if (hitRestoreBtn || wasAlreadySelected) {
                    return RestoreTouchAction::RESTORE_SELECTED;
                }
                return RestoreTouchAction::NONE;
            }
        }

        return RestoreTouchAction::NONE;
    }

    void ScreenRestore::render() {
        int dispW = static_cast<int>(m_display.getWidth());
        int dispH = static_cast<int>(m_display.getHeight());
        int marginX = m_display.s(30);
        int headerH = m_display.s(64);
        int footerY = dispH - m_display.s(56);

        m_display.drawRect(0, 0, dispW, dispH, Colors::CANVAS_BG);

        // Cabeçalho Horizon OS
        m_display.drawRoundedRect(marginX, m_display.s(17), m_display.s(4), m_display.s(30), m_display.s(2), Colors::CYAN_BASE);
        m_display.drawText(marginX + m_display.s(14), m_display.s(18), "Restaurar da Nuvem", m_display.s(24), Colors::TEXT_PRIMARY);

        bool loading = m_loading.load(std::memory_order_relaxed);
        std::vector<RestoreCandidate> snapshot;
        std::string errCopy;
        int selIdx = 0;
        int scrollOff = 0;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            snapshot = m_candidates;
            errCopy = m_errorMessage;
            selIdx = m_selectedIndex;
            scrollOff = m_scrollOffset;
        }

        char countBuf[48];
        if (loading) {
            std::snprintf(countBuf, sizeof(countBuf), "Consultando Drive...");
        } else if (snapshot.size() == 1) {
            std::snprintf(countBuf, sizeof(countBuf), "1 save no Drive");
        } else {
            std::snprintf(countBuf, sizeof(countBuf), "%zu saves no Drive", snapshot.size());
        }
        int countH = m_display.s(16);
        int countW = m_display.getFont().measureTextWidth(countBuf, countH);
        m_display.drawText(dispW - m_display.s(36) - countW, m_display.s(23), countBuf, countH, loading ? Colors::CYAN_BRIGHT : Colors::TEXT_MUTED);
        m_display.drawRect(marginX, headerH - m_display.sMin1(1), dispW - 2 * marginX, m_display.sMin1(1), Colors::DIVIDER);

        static constexpr int kMaxVisible = 5;
        bool hasScroll = (static_cast<int>(snapshot.size()) > kMaxVisible);
        int startX = marginX;
        int startY = m_display.s(82);
        int cardW = hasScroll ? (dispW - m_display.s(124)) : (dispW - 2 * marginX);
        int cardH = m_display.s(98);
        int spacing = m_display.s(12);
        int radius = m_display.s(10);

        if (loading && snapshot.empty()) {
            int boxH = m_display.s(150);
            m_display.drawRoundedRect(startX, startY, dispW - 2 * marginX, boxH, radius, Colors::PANEL_BG);
            m_display.drawRoundedRectOutline(startX, startY, dispW - 2 * marginX, boxH, radius, m_display.sMin1(1), Colors::DIVIDER);
            m_display.drawText(startX + m_display.s(28), startY + m_display.s(46), "Consultando saves no Google Drive e comparando com o console...", m_display.s(19), Colors::CYAN_BRIGHT);
            m_display.drawText(startX + m_display.s(28), startY + m_display.s(82), "Aguarde alguns segundos.", m_display.s(15), Colors::TEXT_SECONDARY);
        } else if (!errCopy.empty() && snapshot.empty()) {
            int boxH = m_display.s(170);
            m_display.drawRoundedRect(startX, startY, dispW - 2 * marginX, boxH, radius, Colors::PANEL_BG);
            m_display.drawRoundedRectOutline(startX, startY, dispW - 2 * marginX, boxH, radius, m_display.sMin1(1), Colors::ERROR);
            m_display.drawText(startX + m_display.s(28), startY + m_display.s(36), "Erro ao consultar o Google Drive:", m_display.s(19), Colors::ERROR);
            m_display.drawTextTruncated(startX + m_display.s(28), startY + m_display.s(72), errCopy, m_display.s(15), dispW - 2 * marginX - m_display.s(56), Colors::WARNING);
            m_display.drawText(startX + m_display.s(28), startY + m_display.s(110), "Pressione (X) para tentar novamente.", m_display.s(14), Colors::TEXT_MUTED);
        } else if (snapshot.empty()) {
            int boxH = m_display.s(150);
            m_display.drawRoundedRect(startX, startY, dispW - 2 * marginX, boxH, radius, Colors::PANEL_BG);
            m_display.drawRoundedRectOutline(startX, startY, dispW - 2 * marginX, boxH, radius, m_display.sMin1(1), Colors::DIVIDER);
            m_display.drawText(startX + m_display.s(28), startY + m_display.s(48), "Nenhum save encontrado na pasta configurada do Google Drive.", m_display.s(19), Colors::TEXT_PRIMARY);
            m_display.drawText(startX + m_display.s(28), startY + m_display.s(84), "Realize um Backup Completo na tela inicial ou pressione (X) para atualizar.", m_display.s(15), Colors::TEXT_MUTED);
        } else {
            int endIndex = std::min(static_cast<int>(snapshot.size()), scrollOff + kMaxVisible);
            for (int i = scrollOff; i < endIndex; ++i) {
                int y = startY + (i - scrollOff) * (cardH + spacing);
                bool isSelected = (i == selIdx);
                const auto& cand = snapshot[static_cast<size_t>(i)];

                u32 bg = isSelected ? Colors::CARD_FOCUS : Colors::CARD_IDLE;
                m_display.drawRoundedRect(startX, y, cardW, cardH, radius, bg);
                m_display.drawRoundedRectOutline(startX, y, cardW, cardH, radius, m_display.sMin1(1), Colors::DIVIDER);

                const auto& meta = m_textures.getGameMetadata(cand.driveFile.titleId);

                // Ícone oficial ns:app
                int iconSize = m_display.s(64);
                int iconX = startX + m_display.s(15);
                int iconY = y + (cardH - iconSize) / 2;
                int iconRadius = m_display.s(8);

                if (meta.icon.valid && !meta.icon.pixels.empty()) {
                    m_display.drawRoundedTexture(iconX, iconY, iconSize, iconSize, iconRadius, meta.icon.pixels.data(), meta.icon.width, meta.icon.height);
                } else {
                    m_display.drawRoundedRect(iconX, iconY, iconSize, iconSize, iconRadius, Colors::PANEL_BG);
                    m_display.drawGamepadIcon(iconX + iconSize / 2, iconY + iconSize / 2, m_display.s(30), Colors::TEXT_SECONDARY);
                }
                m_display.drawRoundedRectOutline(iconX, iconY, iconSize, iconSize, iconRadius, m_display.sMin1(1), Colors::DIVIDER);

                // Botão tátil [ Restaurar ] à direita
                int btnW = m_display.s(140);
                int btnH = m_display.s(38);
                int btnX = startX + cardW - btnW - m_display.s(18);
                int btnY = y + (cardH - btnH) / 2;
                u32 btnBg = isSelected ? Colors::SUCCESS_ICON : Colors::PANEL_BG;
                u32 btnTxt = isSelected ? Colors::TEXT_PRIMARY : Colors::SUCCESS_TEXT;
                m_display.drawRoundedRect(btnX, btnY, btnW, btnH, m_display.s(8), btnBg);
                if (!isSelected) {
                    m_display.drawRoundedRectOutline(btnX, btnY, btnW, btnH, m_display.s(8), m_display.sMin1(1), Colors::DIVIDER);
                }
                int btnFontH = m_display.s(15);
                int lblW = m_display.getFont().measureTextWidth("Restaurar", btnFontH);
                m_display.drawText(btnX + (btnW - lblW) / 2, btnY + (btnH - btnFontH) / 2 - m_display.sMin1(1), "Restaurar", btnFontH, btnTxt);

                // Nome e linhas de comparação Drive vs Local com truncamento seguro
                int textX = iconX + iconSize + m_display.s(18);
                int textMaxW = std::max(m_display.s(80), btnX - textX - m_display.s(18));
                m_display.drawTextTruncated(textX, y + m_display.s(12), meta.name, m_display.s(19), textMaxW, Colors::TEXT_PRIMARY);

                std::string driveDate = Utils::TimeUtil::formatUtcDateTime(cand.driveFile.modifiedTime);
                std::string driveSize = formatSize(cand.driveFile.size);
                char driveLine[160];
                std::snprintf(driveLine, sizeof(driveLine), "Nuvem (Drive):  %s   •   %s", driveDate.c_str(), driveSize.c_str());
                m_display.drawTextTruncated(textX, y + m_display.s(42), driveLine, m_display.s(14), textMaxW, Colors::ACTION_CLOUD);

                char localLine[160];
                if (cand.hasLocalSave) {
                    std::string localDate = Utils::TimeUtil::formatUtcDateTime(cand.localModifiedTime);
                    std::string localSize = formatSize(cand.localSizeBytes);
                    std::snprintf(localLine, sizeof(localLine), "Local (Switch): %s   •   %s", localDate.c_str(), localSize.c_str());
                    u32 localCol = (cand.driveFile.modifiedTime > cand.localModifiedTime) ? Colors::WARNING : Colors::SUCCESS_TEXT;
                    m_display.drawTextTruncated(textX, y + m_display.s(66), localLine, m_display.s(14), textMaxW, localCol);
                } else {
                    std::snprintf(localLine, sizeof(localLine), "Local (Switch): Nenhum save local encontrado");
                    m_display.drawTextTruncated(textX, y + m_display.s(66), localLine, m_display.s(14), textMaxW, Colors::TEXT_MUTED);
                }

                if (isSelected) {
                    m_display.drawFocusBorder(startX, y, cardW, cardH, radius);
                }
            }

            if (hasScroll) {
                int scrollX = dispW - m_display.s(76);
                int btnW = m_display.s(46);
                int btnH = m_display.s(54);
                bool canUp = (scrollOff > 0);
                bool canDown = (scrollOff + kMaxVisible < static_cast<int>(snapshot.size()));

                m_display.drawRoundedRect(scrollX, startY, btnW, btnH, m_display.s(8), canUp ? Colors::CARD_IDLE : Colors::PANEL_BG);
                m_display.drawRoundedRectOutline(scrollX, startY, btnW, btnH, m_display.s(8), m_display.sMin1(1), Colors::DIVIDER);
                m_display.drawText(scrollX + m_display.s(16), startY + m_display.s(16), "^", m_display.s(20), canUp ? Colors::CYAN_BASE : Colors::TEXT_MUTED);

                int downY = footerY - m_display.s(72);
                m_display.drawRoundedRect(scrollX, downY, btnW, btnH, m_display.s(8), canDown ? Colors::CARD_IDLE : Colors::PANEL_BG);
                m_display.drawRoundedRectOutline(scrollX, downY, btnW, btnH, m_display.s(8), m_display.sMin1(1), Colors::DIVIDER);
                m_display.drawText(scrollX + m_display.s(16), downY + m_display.s(16), "v", m_display.s(20), canDown ? Colors::CYAN_BASE : Colors::TEXT_MUTED);
            }
        }

        static constexpr FooterPrompt kPrompts[] = {
            {"B", "Voltar", static_cast<int>(RestoreTouchAction::BACK)},
            {"X", "Atualizar", static_cast<int>(RestoreTouchAction::REFRESH)},
            {"Y", "Restaurar Todos", static_cast<int>(RestoreTouchAction::RESTORE_ALL)},
            {"A", "Restaurar Jogo", static_cast<int>(RestoreTouchAction::RESTORE_SELECTED)}
        };
        m_footerHitCount = sizeof(kPrompts) / sizeof(kPrompts[0]);
        m_display.renderFooterBar(kPrompts, m_footerHitCount, m_footerHits.data(), m_footerHits.size());
    }

} // namespace UI
