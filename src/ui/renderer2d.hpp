#pragma once
#include "../common.hpp"
#include "font_renderer.hpp"
#include "../utils/log.hpp"
#include <cstring>
#include <cmath>
#include <string_view>
#include <algorithm>
#include <cstdio>

namespace UI {

    inline constexpr u32 RGBA(u8 r, u8 g, u8 b, u8 a = 255) noexcept {
        return (static_cast<u32>(r)) |
               (static_cast<u32>(g) << 8) |
               (static_cast<u32>(b) << 16) |
               (static_cast<u32>(a) << 24);
    }

    namespace Colors {
        // Paleta Horizon OS Dark Nativo
        constexpr u32 CANVAS_BG       = RGBA(0x2D, 0x2D, 0x2D);
        constexpr u32 PANEL_BG        = RGBA(0x24, 0x24, 0x24);
        constexpr u32 CARD_IDLE       = RGBA(0x38, 0x38, 0x38);
        constexpr u32 CARD_FOCUS      = RGBA(0x40, 0x40, 0x40);
        constexpr u32 CARD_DIMMED     = RGBA(0x31, 0x31, 0x31);
        constexpr u32 MODAL_BG        = RGBA(0x33, 0x33, 0x33);
        constexpr u32 MODAL_BACKDROP  = RGBA(0x00, 0x00, 0x00, 166);
        constexpr u32 DIVIDER         = RGBA(0x4A, 0x4A, 0x4A);

        // Cursor / Acento Switch Cyan
        constexpr u32 CYAN_BASE       = RGBA(0x00, 0xC3, 0xE3);
        constexpr u32 CYAN_BRIGHT     = RGBA(0x66, 0xF0, 0xFF);

        // Tipografia
        constexpr u32 TEXT_PRIMARY    = RGBA(0xFF, 0xFF, 0xFF);
        constexpr u32 TEXT_SECONDARY  = RGBA(0xB8, 0xB8, 0xB8);
        constexpr u32 TEXT_MUTED      = RGBA(0x8A, 0x8A, 0x8A);
        constexpr u32 TEXT_DARK       = RGBA(0x1E, 0x1E, 0x1E);

        // Cores Semânticas
        constexpr u32 SUCCESS_ICON    = RGBA(0x34, 0xA8, 0x53);
        constexpr u32 SUCCESS_TEXT    = RGBA(0x57, 0xD1, 0x78);
        constexpr u32 WARNING         = RGBA(0xF5, 0xB7, 0x00);
        constexpr u32 ERROR           = RGBA(0xE5, 0x48, 0x4D);
        constexpr u32 ACTION_CLOUD    = RGBA(0x3B, 0x9E, 0xFF);
        constexpr u32 BADGE_BG        = RGBA(0xF0, 0xF0, 0xF0);

        constexpr u32 DRIVE_YELLOW    = WARNING;
        constexpr u32 DRIVE_GREEN     = SUCCESS_ICON;
        constexpr u32 DRIVE_BLUE      = ACTION_CLOUD;
    }

    struct TouchEvent {
        bool tapped = false;
        int x = 0;
        int y = 0;
    };

    struct Rect {
        int x = 0;
        int y = 0;
        int w = 0;
        int h = 0;

        constexpr bool contains(int px, int py) const noexcept {
            return px >= x && px < (x + w) && py >= y && py < (y + h);
        }
    };

    struct FooterPrompt {
        const char* button = "";
        const char* label = "";
        int actionId = 0;
    };

    struct FooterHitBox {
        Rect bounds{};
        int actionId = -1;
    };

    class Display {
    public:
        Display()
            : m_initialized(false),
              m_width(1280),
              m_height(720),
              m_stride(1280),
              m_framebuffer(nullptr),
              m_isDocked(false),
              m_frameCounter(0) {}

        ~Display() {
            cleanup();
        }

        bool init() {
#ifdef __SWITCH__
            NWindow* win = nwindowGetDefault();
            m_isDocked = (appletGetOperationMode() != AppletOperationMode_Handheld);
            m_width = m_isDocked ? 1920 : 1280;
            m_height = m_isDocked ? 1080 : 720;
            Result rc = framebufferCreate(&m_fb, win, m_width, m_height, PIXEL_FORMAT_RGBA_8888, 2);
            if (R_FAILED(rc)) {
                char errBuf[64];
                std::snprintf(errBuf, sizeof(errBuf), "Falha no framebufferCreate: 0x%X", rc);
                Utils::Logger::log("GFX", errBuf);
                return false;
            }
            rc = framebufferMakeLinear(&m_fb);
            if (R_FAILED(rc)) {
                char errBuf[64];
                std::snprintf(errBuf, sizeof(errBuf), "Falha no framebufferMakeLinear: 0x%X", rc);
                Utils::Logger::log("GFX", errBuf);
                framebufferClose(&m_fb);
                return false;
            }
            m_initialized = true;
#else
            m_width = 1280;
            m_height = 720;
            m_stride = 1280;
            m_mockBuffer.resize(static_cast<size_t>(m_width * m_height));
            m_initialized = true;
#endif
            m_font.init();
            return m_initialized;
        }

        void cleanup() {
            m_font.close();
#ifdef __SWITCH__
            if (m_initialized) {
                framebufferClose(&m_fb);
                m_initialized = false;
            }
#endif
        }

        void updateResolutionMode() {
#ifdef __SWITCH__
            bool currentDocked = (appletGetOperationMode() != AppletOperationMode_Handheld);
            if (currentDocked != m_isDocked) {
                m_isDocked = currentDocked;
                m_width = m_isDocked ? 1920 : 1280;
                m_height = m_isDocked ? 1080 : 720;
                if (m_initialized) {
                    framebufferClose(&m_fb);
                    m_initialized = false;
                }
                NWindow* win = nwindowGetDefault();
                Result rc = framebufferCreate(&m_fb, win, m_width, m_height, PIXEL_FORMAT_RGBA_8888, 2);
                if (R_SUCCEEDED(rc)) {
                    framebufferMakeLinear(&m_fb);
                    m_initialized = true;
                }
            }
#endif
        }

        u32 getWidth() const noexcept { return m_width; }
        u32 getHeight() const noexcept { return m_height; }
        bool isDocked() const noexcept { return m_isDocked; }
        float getScale() const noexcept { return static_cast<float>(m_height) / 720.0f; }

        int s(int px720) const noexcept {
            return static_cast<int>(std::lround(static_cast<float>(px720) * getScale()));
        }

        int sMin1(int px720) const noexcept {
            return std::max(1, s(px720));
        }

        u32 getFocusPulseColor() const noexcept {
            float t = 0.5f + 0.5f * std::sin(static_cast<float>(m_frameCounter) * 0.085f);
            u8 r = static_cast<u8>(std::lround(0.0f + 102.0f * t));
            u8 g = static_cast<u8>(std::lround(195.0f + 45.0f * t));
            u8 b = static_cast<u8>(std::lround(227.0f + 28.0f * t));
            return RGBA(r, g, b, 255);
        }

        FontRenderer& getFont() noexcept { return m_font; }

        void startFrame() {
            ++m_frameCounter;
#ifdef __SWITCH__
            updateResolutionMode();
            m_framebuffer = reinterpret_cast<u32*>(framebufferBegin(&m_fb, &m_stride));
            if (m_framebuffer) {
                m_stride /= sizeof(u32);
            }
#else
            m_framebuffer = m_mockBuffer.data();
            m_stride = m_width;
#endif
        }

        void endFrame() {
#ifdef __SWITCH__
            if (m_framebuffer) {
                framebufferEnd(&m_fb);
                m_framebuffer = nullptr;
            }
#endif
        }

        inline void setPixel(int x, int y, u32 color) noexcept {
            if (!m_framebuffer || x < 0 || x >= static_cast<int>(m_width) || y < 0 || y >= static_cast<int>(m_height)) return;
            u32 a = (color >> 24) & 0xFF;
            if (a == 0) return;

            u32* dst = &m_framebuffer[static_cast<size_t>(y) * m_stride + static_cast<size_t>(x)];
            if (a == 255) {
                *dst = color;
                return;
            }

            u32 dstColor = *dst;
            u32 rb = (color & 0x00FF00FF) * a + (dstColor & 0x00FF00FF) * (255 - a);
            u32 g  = (color & 0x0000FF00) * a + (dstColor & 0x0000FF00) * (255 - a);
            *dst = ((rb >> 8) & 0x00FF00FF) | ((g >> 8) & 0x0000FF00) | 0xFF000000;
        }

        void drawRect(int x, int y, int w, int h, u32 color) {
            if (!m_framebuffer || w <= 0 || h <= 0) return;
            int x1 = std::max(0, x);
            int y1 = std::max(0, y);
            int x2 = std::min(static_cast<int>(m_width), x + w);
            int y2 = std::min(static_cast<int>(m_height), y + h);
            if (x1 >= x2 || y1 >= y2) return;

            u32 a = (color >> 24) & 0xFF;
            if (a == 0) return;

            if (a == 255) {
                size_t span = static_cast<size_t>(x2 - x1);
                for (int cy = y1; cy < y2; ++cy) {
                    u32* row = &m_framebuffer[static_cast<size_t>(cy) * m_stride + static_cast<size_t>(x1)];
                    std::fill_n(row, span, color);
                }
                return;
            }

            for (int cy = y1; cy < y2; ++cy) {
                for (int cx = x1; cx < x2; ++cx) {
                    setPixel(cx, cy, color);
                }
            }
        }

        void drawRoundedRect(int x, int y, int w, int h, int radius, u32 color) {
            if (w <= 0 || h <= 0) return;
            int r = std::clamp(radius, 0, std::min(w / 2, h / 2));
            if (r == 0) {
                drawRect(x, y, w, h, color);
                return;
            }

            drawRect(x + r, y, w - 2 * r, h, color);
            drawRect(x, y + r, r, h - 2 * r, color);
            drawRect(x + w - r, y + r, r, h - 2 * r, color);

            drawCorner(x + r, y + r, r, 1, color);
            drawCorner(x + w - r - 1, y + r, r, 2, color);
            drawCorner(x + r, y + h - r - 1, r, 4, color);
            drawCorner(x + w - r - 1, y + h - r - 1, r, 8, color);
        }

        void drawRoundedRectOutline(int x, int y, int w, int h, int radius, int thickness, u32 color) {
            if (w <= 0 || h <= 0 || thickness <= 0) return;
            int t = std::min(thickness, std::min(w / 2, h / 2));
            int r = std::clamp(radius, 0, std::min(w / 2, h / 2));
            if (r <= t) {
                drawRect(x, y, w, t, color);
                drawRect(x, y + h - t, w, t, color);
                drawRect(x, y + t, t, h - 2 * t, color);
                drawRect(x + w - t, y + t, t, h - 2 * t, color);
                return;
            }

            drawRect(x + r, y, w - 2 * r, t, color);
            drawRect(x + r, y + h - t, w - 2 * r, t, color);
            drawRect(x, y + r, t, h - 2 * r, color);
            drawRect(x + w - t, y + r, t, h - 2 * r, color);

            int innerR = r - t;
            drawCornerRing(x + r, y + r, r, innerR, 1, color);
            drawCornerRing(x + w - r - 1, y + r, r, innerR, 2, color);
            drawCornerRing(x + r, y + h - r - 1, r, innerR, 4, color);
            drawCornerRing(x + w - r - 1, y + h - r - 1, r, innerR, 8, color);
        }

        void drawFocusBorder(int x, int y, int w, int h, int radius) {
            int thickness = std::max(3, s(3));
            drawRoundedRectOutline(x, y, w, h, radius, thickness, getFocusPulseColor());
        }

        void drawText(int x, int y, std::string_view text, int pixelHeight, u32 color) {
            if (text.empty() || !m_framebuffer || pixelHeight <= 0) return;
            const char* cur = text.data();
            const char* end = cur + text.size();
            int penX = x;

            while (cur < end) {
                uint32_t cp = FontRenderer::decodeUtf8(cur, end);
                if (cp == 0) break;
                const CachedGlyph* g = m_font.getGlyph(cp, pixelHeight);
                if (!g) continue;

                if (!g->bitmap.empty()) {
                    int drawX = penX + g->xoff;
                    int drawY = y + pixelHeight + g->yoff;

                    for (int gy = 0; gy < g->height; ++gy) {
                        for (int gx = 0; gx < g->width; ++gx) {
                            uint8_t alpha = g->bitmap[static_cast<size_t>(gy * g->width + gx)];
                            if (alpha > 0) {
                                u32 blended = (color & 0x00FFFFFF) | (static_cast<u32>(alpha) << 24);
                                setPixel(drawX + gx, drawY + gy, blended);
                            }
                        }
                    }
                }
                penX += g->xadvance;
            }
        }

        void drawTextTruncated(int x, int y, std::string_view text, int pixelHeight, int maxWidth, u32 color) {
            if (text.empty() || maxWidth <= 0 || !m_framebuffer || pixelHeight <= 0) return;
            if (m_font.measureTextWidth(text, pixelHeight) <= maxWidth) {
                drawText(x, y, text, pixelHeight, color);
                return;
            }

            static constexpr std::string_view kEllipsis = "...";
            int ellipsisW = m_font.measureTextWidth(kEllipsis, pixelHeight);
            if (maxWidth <= ellipsisW) {
                drawText(x, y, kEllipsis, pixelHeight, color);
                return;
            }

            int limitW = maxWidth - ellipsisW;
            const char* start = text.data();
            const char* cur = start;
            const char* end = start + text.size();
            const char* goodEnd = start;
            int accW = 0;

            while (cur < end) {
                const char* next = cur;
                uint32_t cp = FontRenderer::decodeUtf8(next, end);
                if (cp == 0) break;
                const CachedGlyph* g = m_font.getGlyph(cp, pixelHeight);
                int adv = g ? g->xadvance : (pixelHeight * 5) / 8;
                if (accW + adv > limitW) break;
                accW += adv;
                goodEnd = next;
                cur = next;
            }

            std::string_view prefix(start, static_cast<size_t>(goodEnd - start));
            drawText(x, y, prefix, pixelHeight, color);
            drawText(x + accW, y, kEllipsis, pixelHeight, color);
        }

        void drawTexture(int x, int y, int w, int h, const u32* pixels, int srcW, int srcH) {
            if (!pixels || srcW <= 0 || srcH <= 0 || w <= 0 || h <= 0 || !m_framebuffer) return;

            for (int dy = 0; dy < h; ++dy) {
                int sy = (dy * srcH) / h;
                for (int dx = 0; dx < w; ++dx) {
                    int sx = (dx * srcW) / w;
                    u32 col = pixels[static_cast<size_t>(sy * srcW + sx)];
                    setPixel(x + dx, y + dy, col);
                }
            }
        }

        void drawRoundedTexture(int x, int y, int w, int h, int radius, const u32* pixels, int srcW, int srcH) {
            if (!pixels || srcW <= 0 || srcH <= 0 || w <= 0 || h <= 0 || !m_framebuffer) return;
            int r = std::clamp(radius, 0, std::min(w / 2, h / 2));
            if (r == 0) {
                drawTexture(x, y, w, h, pixels, srcW, srcH);
                return;
            }

            int r2 = r * r;
            for (int dy = 0; dy < h; ++dy) {
                int sy = (dy * srcH) / h;
                bool inTop = (dy < r);
                bool inBot = (dy >= h - r);
                int cy = inTop ? (r - 1 - dy) : (inBot ? (dy - (h - r)) : 0);
                int cy2 = cy * cy;

                for (int dx = 0; dx < w; ++dx) {
                    if (inTop || inBot) {
                        bool inLeft = (dx < r);
                        bool inRight = (dx >= w - r);
                        if (inLeft || inRight) {
                            int cx = inLeft ? (r - 1 - dx) : (dx - (w - r));
                            if (cx * cx + cy2 > r2) continue;
                        }
                    }
                    int sx = (dx * srcW) / w;
                    u32 col = pixels[static_cast<size_t>(sy * srcW + sx)];
                    setPixel(x + dx, y + dy, col);
                }
            }
        }

        void fillCircle(int cx, int cy, int radius, u32 color) {
            if (radius <= 0 || !m_framebuffer) return;
            int r2 = radius * radius;
            for (int y = -radius; y <= radius; ++y) {
                int dy2 = y * y;
                for (int x = -radius; x <= radius; ++x) {
                    if (x * x + dy2 <= r2) {
                        setPixel(cx + x, cy + y, color);
                    }
                }
            }
        }

        int drawButtonGlyph(int x, int centerY, std::string_view btn, int radius) {
            int fontH = std::max(10, (radius * 12) / 10);
            int textW = m_font.measureTextWidth(btn, fontH);
            int minW = radius * 2;
            int w = std::max(minW, textW + radius);
            int h = radius * 2;
            int y = centerY - radius;

            drawRoundedRect(x, y, w, h, radius, Colors::BADGE_BG);
            int tx = x + (w - textW) / 2;
            int ty = centerY - (fontH / 2) - sMin1(1);
            drawText(tx, ty, btn, fontH, Colors::TEXT_DARK);
            return w;
        }

        void renderFooterBar(
            const FooterPrompt* prompts,
            size_t count,
            FooterHitBox* outHits = nullptr,
            size_t maxHits = 0
        ) {
            int dispW = static_cast<int>(m_width);
            int dispH = static_cast<int>(m_height);
            int footerH = s(56);
            int footerY = dispH - footerH;
            int marginX = s(30);

            drawRect(0, footerY, dispW, footerH, Colors::CANVAS_BG);
            drawRect(marginX, footerY, dispW - 2 * marginX, sMin1(1), Colors::DIVIDER);

            if (!prompts || count == 0) return;

            static constexpr size_t kMaxItems = 8;
            size_t n = std::min(count, kMaxItems);
            int fontH = s(17);
            int glyphR = s(11);
            int glyphGap = s(8);
            int itemGap = s(24);

            int itemWidths[kMaxItems]{};
            int glyphWidths[kMaxItems]{};
            int totalW = 0;

            for (size_t i = 0; i < n; ++i) {
                std::string_view btnSv(prompts[i].button ? prompts[i].button : "");
                std::string_view lblSv(prompts[i].label ? prompts[i].label : "");
                int btnFontH = std::max(10, (glyphR * 12) / 10);
                int gw = std::max(glyphR * 2, m_font.measureTextWidth(btnSv, btnFontH) + glyphR);
                int lw = m_font.measureTextWidth(lblSv, fontH);
                glyphWidths[i] = gw;
                itemWidths[i] = gw + glyphGap + lw;
                totalW += itemWidths[i];
                if (i + 1 < n) totalW += itemGap;
            }

            int curX = dispW - s(36) - totalW;
            int centerY = footerY + footerH / 2;
            int textY = centerY - (fontH / 2) - sMin1(1);

            for (size_t i = 0; i < n; ++i) {
                std::string_view btnSv(prompts[i].button ? prompts[i].button : "");
                std::string_view lblSv(prompts[i].label ? prompts[i].label : "");

                drawButtonGlyph(curX, centerY, btnSv, glyphR);
                drawText(curX + glyphWidths[i] + glyphGap, textY, lblSv, fontH, Colors::TEXT_PRIMARY);

                if (outHits && i < maxHits) {
                    outHits[i].bounds = Rect{curX - s(6), footerY, itemWidths[i] + s(12), footerH};
                    outHits[i].actionId = prompts[i].actionId;
                }

                curX += itemWidths[i] + itemGap;
            }
        }

        void drawGoogleDriveIcon(int cx, int cy, int size) {
            int half = size / 2;
            int w = std::max(2, static_cast<int>(static_cast<float>(size) * 0.35f));
            int stroke = std::max(2, size / 12);
            for (int dy = -half; dy <= 0; ++dy) {
                int sx = cx + (-dy / 2);
                drawRect(sx, cy + dy, w, stroke, Colors::DRIVE_YELLOW);
            }
            for (int dy = 0; dy <= half; ++dy) {
                int sx = cx + (dy / 2);
                drawRect(sx, cy + dy, w, stroke, Colors::DRIVE_GREEN);
            }
            int h = std::max(2, static_cast<int>(static_cast<float>(size) * 0.40f));
            for (int dx = -half; dx <= 0; ++dx) {
                int sy = cy + (-dx / 2);
                drawRect(cx + dx, sy, stroke, h, Colors::DRIVE_BLUE);
            }
        }

        void drawCloudUploadIcon(int cx, int cy, int size, u32 color) {
            int r = std::max(3, size / 4);
            fillCircle(cx - r, cy, r, color);
            fillCircle(cx, cy - r / 2, static_cast<int>(static_cast<float>(r) * 1.3f), color);
            fillCircle(cx + r, cy, r, color);
            drawRect(cx - r, cy, r * 2, r, color);

            u32 arrowColor = Colors::PANEL_BG;
            int ah = std::max(4, size / 3);
            int stemW = std::max(2, size / 7);
            int tipSpan = std::max(4, size / 4);
            drawRect(cx - stemW / 2, cy - ah / 4, stemW, ah, arrowColor);
            for (int i = 0; i <= tipSpan; ++i) {
                drawRect(cx - i, cy - ah / 4 + i, i * 2 + 1, 1, arrowColor);
            }
        }

        void drawCloudDownloadIcon(int cx, int cy, int size, u32 color) {
            int r = std::max(3, size / 4);
            fillCircle(cx - r, cy, r, color);
            fillCircle(cx, cy - r / 2, static_cast<int>(static_cast<float>(r) * 1.3f), color);
            fillCircle(cx + r, cy, r, color);
            drawRect(cx - r, cy, r * 2, r, color);

            u32 arrowColor = Colors::PANEL_BG;
            int ah = std::max(4, size / 3);
            int stemW = std::max(2, size / 7);
            int tipSpan = std::max(4, size / 4);
            int topY = cy - ah / 3;
            int tipY = topY + ah;
            drawRect(cx - stemW / 2, topY, stemW, std::max(2, ah - tipSpan), arrowColor);
            for (int i = 0; i <= tipSpan; ++i) {
                drawRect(cx - (tipSpan - i), tipY - tipSpan + i, (tipSpan - i) * 2 + 1, 1, arrowColor);
            }
        }

        void drawGamepadIcon(int cx, int cy, int size, u32 color) {
            int w = size;
            int h = std::max(6, (size * 2) / 3);
            int x = cx - w / 2;
            int y = cy - h / 2;
            drawRoundedRect(x, y, w, h, std::max(3, size / 5), color);

            int dArm = std::max(3, size / 4);
            int dThick = std::max(2, size / 9);
            int dX = x + std::max(4, size / 4);
            int dY = cy;
            drawRect(dX - dArm / 2, dY - dThick / 2, dArm, dThick, Colors::PANEL_BG);
            drawRect(dX - dThick / 2, dY - dArm / 2, dThick, dArm, Colors::PANEL_BG);

            int bX = x + w - std::max(5, size / 4);
            int bY = cy;
            int btnOff = std::max(2, size / 9);
            int btnR = std::max(1, size / 18);
            fillCircle(bX, bY - btnOff, btnR, Colors::WARNING);
            fillCircle(bX, bY + btnOff, btnR, Colors::SUCCESS_ICON);
            fillCircle(bX - btnOff, bY, btnR, Colors::ACTION_CLOUD);
            fillCircle(bX + btnOff, bY, btnR, Colors::ERROR);
        }

    private:
        void drawCorner(int cx, int cy, int r, int mask, u32 color) {
            int r2 = r * r;
            for (int dy = -r; dy <= 0; ++dy) {
                for (int dx = -r; dx <= 0; ++dx) {
                    if (dx * dx + dy * dy <= r2) {
                        if (mask == 1) setPixel(cx + dx, cy + dy, color);
                        else if (mask == 2) setPixel(cx - dx, cy + dy, color);
                        else if (mask == 4) setPixel(cx + dx, cy - dy, color);
                        else if (mask == 8) setPixel(cx - dx, cy - dy, color);
                    }
                }
            }
        }

        void drawCornerRing(int cx, int cy, int outerR, int innerR, int mask, u32 color) {
            int outer2 = outerR * outerR;
            int inner2 = innerR * innerR;
            for (int dy = -outerR; dy <= 0; ++dy) {
                for (int dx = -outerR; dx <= 0; ++dx) {
                    int d2 = dx * dx + dy * dy;
                    if (d2 <= outer2 && d2 >= inner2) {
                        if (mask == 1) setPixel(cx + dx, cy + dy, color);
                        else if (mask == 2) setPixel(cx - dx, cy + dy, color);
                        else if (mask == 4) setPixel(cx + dx, cy - dy, color);
                        else if (mask == 8) setPixel(cx - dx, cy - dy, color);
                    }
                }
            }
        }

#ifdef __SWITCH__
        Framebuffer m_fb{};
#else
        std::vector<u32> m_mockBuffer;
#endif
        bool m_initialized;
        u32 m_width;
        u32 m_height;
        u32 m_stride;
        u32* m_framebuffer;
        bool m_isDocked;
        u64 m_frameCounter;
        FontRenderer m_font;
    };

} // namespace UI
