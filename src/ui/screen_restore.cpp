#include "screen_restore.hpp"
#include "icons.hpp"
#include "../storage/sync_manifest.hpp"
#include "../storage/zip_util.hpp"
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
        m_dataRevision.fetch_add(1, std::memory_order_relaxed);
        m_fetchThread = std::thread(&ScreenRestore::fetchWorker, this);
    }

    void ScreenRestore::fetchWorker() {
        std::string err;
        std::vector<Network::DriveFileInfo> driveFiles = m_client.listDriveSaves(&err, &m_cancelFetch);

        AccountUid uid{};
        Storage::SaveManager::getActiveAccount(uid);
        std::string uidStr = Storage::SaveManager::formatUid(uid);
        Storage::SyncManifest manifest;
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

#ifdef __SWITCH__
                Core::ScopedMountedSave mountGuard(df.titleId, uid, true);
                if (mountGuard.isMounted()) {
                    u32 locCrc = 0;
                    uint64_t locBytes = 0;
                    if (Storage::ZipUtil::calculateDirectoryCrc32("save:/", locCrc, locBytes, &m_cancelFetch)) {
                        cand.hasLocalCrc = true;
                        cand.localCrc = locCrc;
                    }
                }
#endif
            }

            Storage::ManifestEntry mEntry;
            bool hasManifest = manifest.getEntry(uidStr, df.titleId, mEntry);

            Core::SyncStateInput evalIn;
            evalIn.hasLocalSave = cand.hasLocalSave;
            evalIn.hasLocalCrc = cand.hasLocalCrc;
            evalIn.localCrc = cand.localCrc;
            evalIn.hasRemoteCrc = df.hasAppCrc32;
            evalIn.remoteCrc = df.appCrc32;
            evalIn.hasLastSyncedCrc = (hasManifest && mEntry.hasCrc);
            evalIn.lastSyncedCrc = mEntry.lastSyncedCrc32;
            evalIn.localModifiedTime = cand.localModifiedTime;
            evalIn.remoteModifiedTime = df.modifiedTime;
            cand.conflictStatus = Core::evaluateConflictStatus(evalIn);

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
        m_dataRevision.fetch_add(1, std::memory_order_relaxed);
    }

    uint64_t ScreenRestore::getStaticStateKey() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        uint64_t h = 14695981039346656037ULL;
        h = fnv1aMix(h, m_loading.load(std::memory_order_relaxed) ? 1ULL : 0ULL);
        h = fnv1aMix(h, static_cast<uint64_t>(m_candidates.size()));
        h = fnv1aMix(h, static_cast<uint64_t>(m_selectedIndex));
        h = fnv1aMix(h, static_cast<uint64_t>(m_scrollOffset));
        h = fnv1aMix(h, m_conflictConfirmOpen ? 1ULL : 0ULL);
        h = fnv1aMix(h, static_cast<uint64_t>(m_conflictConfirmFocus));
        h = fnv1aMix(h, m_dataRevision.load(std::memory_order_relaxed));
        h = fnv1aMixStr(h, m_errorMessage);
        u8 activeFlash = (m_pressFlash.framesLeft > 0) ? m_pressFlash.alphaFor(m_pressFlash.targetId) : 0;
        h = fnv1aMix(h, (static_cast<uint64_t>(m_pressFlash.targetId) << 8) | static_cast<uint64_t>(activeFlash));
        return h;
    }

    std::string ScreenRestore::formatSize(size_t bytes) {
        if (bytes == 0U) {
            return "0 B";
        }
        if (bytes < 1024U) {
            return std::to_string(bytes) + " B";
        }
        if (bytes < 1024U * 1024U) {
            const uint64_t tenths = (static_cast<uint64_t>(bytes) * 10ULL + 512ULL) / 1024ULL;
            return std::to_string(tenths / 10ULL) + "." + std::to_string(tenths % 10ULL) + " KB";
        }
        const uint64_t hundredths = (static_cast<uint64_t>(bytes) * 100ULL + (512ULL * 1024ULL)) / (1024ULL * 1024ULL);
        const uint64_t frac = hundredths % 100ULL;
        return std::to_string(hundredths / 100ULL) + "." + (frac < 10ULL ? "0" : "") + std::to_string(frac) + " MB";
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
        if (m_conflictConfirmOpen) {
            if (kDown & (HidNpadButton_Left | HidNpadButton_StickLLeft |
                         HidNpadButton_Right | HidNpadButton_StickLRight)) {
                m_conflictConfirmFocus = (m_conflictConfirmFocus == 0) ? 1 : 0;
            }
            return;
        }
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

        if (m_conflictConfirmOpen) {
            if (m_conflictConfirmBtn.contains(touch.x, touch.y)) {
                m_conflictConfirmOpen = false;
                m_conflictConfirmFocus = 0;
                return RestoreTouchAction::RESTORE_SELECTED;
            }
            if (m_conflictCancelBtn.contains(touch.x, touch.y)) {
                m_conflictConfirmOpen = false;
                m_conflictConfirmFocus = 0;
                return RestoreTouchAction::NONE;
            }
            int dispW = static_cast<int>(m_display.getWidth());
            int dispH = static_cast<int>(m_display.getHeight());
            int modalW = m_display.s(680);
            int modalH = m_display.s(310);
            Rect modalRect{(dispW - modalW) / 2, (dispH - modalH) / 2, modalW, modalH};
            if (!modalRect.contains(touch.x, touch.y)) {
                m_conflictConfirmOpen = false;
                m_conflictConfirmFocus = 0;
            }
            return RestoreTouchAction::NONE;
        }

        for (size_t i = 0; i < m_footerHitCount; ++i) {
            if (m_footerHits[i].bounds.contains(touch.x, touch.y)) {
                if (m_footerHits[i].actionId == static_cast<int>(RestoreTouchAction::RESTORE_SELECTED)) {
                    auto cand = getSelectedCandidate();
                    if (cand.conflictStatus == Core::SyncConflictStatus::DIVERGENT_CONFLICT) {
                        openConflictConfirm();
                        return RestoreTouchAction::NONE;
                    }
                }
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
                int btnX = startX + cardW - m_display.s(174);
                bool hitRestoreBtn = (touch.x >= btnX);
                bool wasAlreadySelected = (m_selectedIndex == i);
                m_selectedIndex = i;
                if (hitRestoreBtn || wasAlreadySelected) {
                    m_pressFlash.trigger(i);
                    if (m_candidates[static_cast<size_t>(i)].conflictStatus == Core::SyncConflictStatus::DIVERGENT_CONFLICT) {
                        openConflictConfirm();
                        return RestoreTouchAction::NONE;
                    }
                    return RestoreTouchAction::RESTORE_SELECTED;
                }
                return RestoreTouchAction::NONE;
            }
        }

        return RestoreTouchAction::NONE;
    }

    void ScreenRestore::renderStatic() {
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
        int countX = dispW - m_display.s(36) - countW;
        int hdrIcoSz = m_display.s(16);
        if (loading) {
            Icons::drawRefreshCircular(m_display, countX - m_display.s(8) - hdrIcoSz / 2, m_display.s(32), hdrIcoSz, Colors::CYAN_BRIGHT);
        } else {
            Icons::drawCloudCheck(m_display, countX - m_display.s(8) - hdrIcoSz / 2, m_display.s(32), hdrIcoSz, Colors::TEXT_MUTED);
        }
        m_display.drawText(countX, m_display.s(23), countBuf, countH, loading ? Colors::CYAN_BRIGHT : Colors::TEXT_MUTED);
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
            Icons::drawWarningTriangle(m_display, startX + m_display.s(38), startY + m_display.s(46), m_display.s(20), Colors::ERROR);
            m_display.drawText(startX + m_display.s(56), startY + m_display.s(36), "Erro ao consultar o Google Drive:", m_display.s(19), Colors::ERROR);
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

                m_display.drawElevatedSurface(startX, y, cardW, cardH, radius, isSelected, false, m_pressFlash.alphaFor(i));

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
                    Icons::drawGamepad(m_display, iconX + iconSize / 2, iconY + iconSize / 2, m_display.s(30), Colors::TEXT_SECONDARY, Colors::PANEL_BG);
                }
                m_display.drawRoundedRectOutline(iconX, iconY, iconSize, iconSize, iconRadius, m_display.sMin1(1), Colors::DIVIDER);

                // Botão tátil [ CloudDownload Restaurar ] à direita
                int btnW = m_display.s(156);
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
                int icoSz = m_display.s(16);
                int icoGap = m_display.s(7);
                int lblW = m_display.getFont().measureTextWidth("Restaurar", btnFontH);
                int totBtnW = icoSz + icoGap + lblW;
                int contentX = btnX + (btnW - totBtnW) / 2;
                Icons::drawCloudDownload(m_display, contentX + icoSz / 2, btnY + btnH / 2, icoSz, btnTxt, btnBg);
                m_display.drawText(contentX + icoSz + icoGap, btnY + (btnH - btnFontH) / 2 - m_display.sMin1(1), "Restaurar", btnFontH, btnTxt);

                // Pílula de Status Comparativo
                Core::SyncConflictStatus stKind = cand.conflictStatus;
                std::string_view pillLbl = "Sincronizado";
                u32 pillAccent = Colors::SUCCESS_TEXT;

                if (stKind == Core::SyncConflictStatus::NEW_FOR_CONSOLE) {
                    pillLbl = "Novo no console";
                    pillAccent = Colors::PURPLE_SOFT;
                } else if (stKind == Core::SyncConflictStatus::DIVERGENT_CONFLICT) {
                    pillLbl = "Conflito divergente";
                    pillAccent = Colors::ERROR;
                } else if (stKind == Core::SyncConflictStatus::CLOUD_NEWER) {
                    pillLbl = "Nuvem mais nova";
                    pillAccent = Colors::ACTION_CLOUD;
                } else if (stKind == Core::SyncConflictStatus::LOCAL_NEWER) {
                    pillLbl = "Local mais recente";
                    pillAccent = Colors::WARNING;
                }

                int pillFontH = m_display.s(12);
                int pillIcoSz = m_display.s(13);
                int pillPadX = m_display.s(10);
                int pillIcoGap = m_display.s(6);
                int pillTxtW = m_display.getFont().measureTextWidth(pillLbl, pillFontH);
                int pillW = pillPadX * 2 + pillIcoSz + pillIcoGap + pillTxtW;
                int pillH = m_display.s(24);
                int pillX = btnX - m_display.s(16) - pillW;
                int pillY = y + m_display.s(11);

                m_display.drawAARoundedBox(
                    static_cast<float>(pillX), static_cast<float>(pillY),
                    static_cast<float>(pillW), static_cast<float>(pillH),
                    static_cast<float>(pillH) * 0.5f,
                    withAlpha(pillAccent, 34)
                );
                m_display.drawAARoundedBoxOutline(
                    static_cast<float>(pillX), static_cast<float>(pillY),
                    static_cast<float>(pillW), static_cast<float>(pillH),
                    static_cast<float>(pillH) * 0.5f, static_cast<float>(m_display.sMin1(1)),
                    withAlpha(pillAccent, 96)
                );

                int pillIcoCx = pillX + pillPadX + pillIcoSz / 2;
                int pillIcoCy = pillY + pillH / 2;
                if (stKind == Core::SyncConflictStatus::NEW_FOR_CONSOLE) {
                    Icons::drawSparklePlus(m_display, pillIcoCx, pillIcoCy, pillIcoSz, pillAccent);
                } else if (stKind == Core::SyncConflictStatus::CLOUD_NEWER) {
                    Icons::drawCloudDownload(m_display, pillIcoCx, pillIcoCy, pillIcoSz, pillAccent,
                                             isSelected ? Colors::CARD_HIGHLIGHT : Colors::CARD_IDLE);
                } else if (stKind == Core::SyncConflictStatus::LOCAL_NEWER ||
                           stKind == Core::SyncConflictStatus::DIVERGENT_CONFLICT) {
                    Icons::drawWarningTriangle(m_display, pillIcoCx, pillIcoCy, pillIcoSz, pillAccent);
                } else {
                    Icons::drawCheckCircle(m_display, pillIcoCx, pillIcoCy, pillIcoSz, pillAccent);
                }
                m_display.drawText(
                    pillX + pillPadX + pillIcoSz + pillIcoGap,
                    pillY + (pillH - pillFontH) / 2 - m_display.sMin1(1),
                    pillLbl,
                    pillFontH,
                    pillAccent
                );

                // Nome do jogo truncado antes da pílula + linhas de comparação Drive vs Local
                int textX = iconX + iconSize + m_display.s(18);
                int titleMaxW = std::max(m_display.s(80), pillX - textX - m_display.s(14));
                int metaMaxW = std::max(m_display.s(80), btnX - textX - m_display.s(18));
                m_display.drawTextTruncated(textX, y + m_display.s(12), meta.name, m_display.s(19), titleMaxW, Colors::TEXT_PRIMARY);

                std::string driveDate = Utils::TimeUtil::formatUtcDateTime(cand.driveFile.modifiedTime);
                std::string driveSize = formatSize(cand.driveFile.size);
                std::string driveLine = "Nuvem (Drive):  " + driveDate + "   (" + driveSize + ")";
                m_display.drawTextTruncated(textX, y + m_display.s(43), driveLine, m_display.s(14), metaMaxW, Colors::ACTION_CLOUD);

                if (cand.hasLocalSave) {
                    std::string localDate = Utils::TimeUtil::formatUtcDateTime(cand.localModifiedTime);
                    std::string localSize = formatSize(cand.localSizeBytes);
                    std::string localLine = "Local (Switch): " + localDate + "   (" + localSize + ")";
                    u32 localCol = (cand.driveFile.modifiedTime > cand.localModifiedTime) ? Colors::WARNING : Colors::SUCCESS_TEXT;
                    m_display.drawTextTruncated(textX, y + m_display.s(67), localLine, m_display.s(14), metaMaxW, localCol);
                } else {
                    m_display.drawTextTruncated(textX, y + m_display.s(67), "Local (Switch): Nenhum save local encontrado", m_display.s(14), metaMaxW, Colors::TEXT_MUTED);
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
                Icons::drawChevronUp(m_display, scrollX + btnW / 2, startY + btnH / 2, m_display.s(22), canUp ? Colors::CYAN_BASE : Colors::TEXT_MUTED);

                int downY = footerY - m_display.s(72);
                m_display.drawRoundedRect(scrollX, downY, btnW, btnH, m_display.s(8), canDown ? Colors::CARD_IDLE : Colors::PANEL_BG);
                m_display.drawRoundedRectOutline(scrollX, downY, btnW, btnH, m_display.s(8), m_display.sMin1(1), Colors::DIVIDER);
                Icons::drawChevronDown(m_display, scrollX + btnW / 2, downY + btnH / 2, m_display.s(22), canDown ? Colors::CYAN_BASE : Colors::TEXT_MUTED);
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

        if (m_conflictConfirmOpen) {
            m_display.drawRect(0, 0, dispW, dispH, Colors::MODAL_BACKDROP);
            int modalW = m_display.s(680);
            int modalH = m_display.s(310);
            int modalX = (dispW - modalW) / 2;
            int modalY = (dispH - modalH) / 2;
            int padX = m_display.s(30);
            int innerW = modalW - 2 * padX;

            m_display.drawRoundedRect(modalX, modalY, modalW, modalH, m_display.s(12), Colors::MODAL_BG);
            m_display.drawRoundedRectOutline(modalX, modalY, modalW, modalH, m_display.s(12), m_display.sMin1(1), Colors::DIVIDER);

            Icons::drawWarningTriangle(m_display, modalX + padX + m_display.s(14), modalY + m_display.s(32), m_display.s(22), Colors::ERROR);
            m_display.drawText(modalX + padX + m_display.s(36), modalY + m_display.s(20), "Conflito Divergente Detectado", m_display.s(22), Colors::TEXT_PRIMARY);
            m_display.drawRect(modalX + padX, modalY + m_display.s(62), innerW, m_display.sMin1(1), Colors::DIVIDER);

            std::string gameTitle = "Save selecionado";
            if (selIdx >= 0 && selIdx < static_cast<int>(snapshot.size())) {
                gameTitle = m_textures.getTitleName(snapshot[static_cast<size_t>(selIdx)].driveFile.titleId);
            }
            m_display.drawTextTruncated(modalX + padX, modalY + m_display.s(82), gameTitle, m_display.s(18), innerW, Colors::WARNING);
            m_display.drawTextTruncated(
                modalX + padX,
                modalY + m_display.s(118),
                "Tanto o console quanto a nuvem foram alterados desde o último sync.",
                m_display.s(15),
                innerW,
                Colors::TEXT_SECONDARY
            );
            m_display.drawTextTruncated(
                modalX + padX,
                modalY + m_display.s(144),
                "Restaurar sobrescreverá o save local após criar um backup preventivo.",
                m_display.s(15),
                innerW,
                Colors::TEXT_SECONDARY
            );

            int btnH = m_display.s(46);
            int btnY = modalY + modalH - m_display.s(76);
            int cancelW = m_display.s(180);
            int confirmW = m_display.s(210);
            int gap = m_display.s(16);

            m_conflictConfirmBtn = Rect{modalX + modalW - padX - confirmW, btnY, confirmW, btnH};
            m_conflictCancelBtn = Rect{m_conflictConfirmBtn.x - gap - cancelW, btnY, cancelW, btnH};

            auto drawDlgBtn = [&](const Rect& r, std::string_view lbl, bool danger, bool focused) {
                u32 bg = focused ? (danger ? Colors::ERROR : Colors::CARD_FOCUS) : Colors::CARD_IDLE;
                m_display.drawRoundedRect(r.x, r.y, r.w, r.h, m_display.s(8), bg);
                m_display.drawRoundedRectOutline(r.x, r.y, r.w, r.h, m_display.s(8), m_display.sMin1(1), Colors::DIVIDER);
                int th = m_display.s(16);
                int tw = m_display.getFont().measureTextWidth(lbl, th);
                m_display.drawText(r.x + (r.w - tw) / 2, r.y + (r.h - th) / 2 - m_display.sMin1(1), lbl, th, Colors::TEXT_PRIMARY);
            };
            drawDlgBtn(m_conflictCancelBtn, "Cancelar (B)", false, m_conflictConfirmFocus == 0);
            drawDlgBtn(m_conflictConfirmBtn, "Sobrescrever (A)", true, m_conflictConfirmFocus == 1);
        }
    }

    void ScreenRestore::renderDynamic() {
        size_t candCount = 0;
        int selIdx = 0;
        int scrollOff = 0;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            candCount = m_candidates.size();
            selIdx = m_selectedIndex;
            scrollOff = m_scrollOffset;
        }

        if (m_conflictConfirmOpen) {
            Rect target = (m_conflictConfirmFocus == 1) ? m_conflictConfirmBtn : m_conflictCancelBtn;
            if (target.w > 0 && target.h > 0) {
                m_display.drawFocusBorder(target.x, target.y, target.w, target.h, m_display.s(8));
            }
        } else if (candCount > 0) {
            static constexpr int kMaxVisible = 5;
            int dispW = static_cast<int>(m_display.getWidth());
            int marginX = m_display.s(30);
            bool hasScroll = (static_cast<int>(candCount) > kMaxVisible);
            int startX = marginX;
            int startY = m_display.s(82);
            int cardW = hasScroll ? (dispW - m_display.s(124)) : (dispW - 2 * marginX);
            int cardH = m_display.s(98);
            int spacing = m_display.s(12);
            int radius = m_display.s(10);

            int endIndex = std::min(static_cast<int>(candCount), scrollOff + kMaxVisible);
            if (selIdx >= scrollOff && selIdx < endIndex) {
                int y = startY + (selIdx - scrollOff) * (cardH + spacing);
                Rect targetFocusRect{startX, y, cardW, cardH};
                Rect lerped = m_focusLerp.update(targetFocusRect);
                m_display.drawFocusBorder(lerped.x, lerped.y, lerped.w, lerped.h, radius);
            }
        }
        m_pressFlash.tick();
    }

    void ScreenRestore::render() {
        renderStatic();
        renderDynamic();
    }

} // namespace UI
