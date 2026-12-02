#pragma once
#include "../common.hpp"
#include "font_renderer.hpp"
#include "../utils/log.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace UI {

    inline constexpr u32 RGBA(u8 r, u8 g, u8 b, u8 a = 255) noexcept {
        return (static_cast<u32>(r)) |
               (static_cast<u32>(g) << 8) |
               (static_cast<u32>(b) << 16) |
               (static_cast<u32>(a) << 24);
    }

    inline constexpr u32 withAlpha(u32 color, u8 alpha) noexcept {
        return (color & 0x00FFFFFFU) | (static_cast<u32>(alpha) << 24);
    }

    [[nodiscard]] inline constexpr uint64_t fnv1aMix(uint64_t hash, uint64_t value) noexcept {
        hash ^= value;
        hash *= 1099511628211ULL;
        return hash;
    }

    [[nodiscard]] inline uint64_t fnv1aMixStr(uint64_t hash, std::string_view sv) noexcept {
        hash = fnv1aMix(hash, static_cast<uint64_t>(sv.size()));
        for (unsigned char c : sv) {
            hash = fnv1aMix(hash, static_cast<uint64_t>(c));
        }
        return hash;
    }

    namespace Colors {
        // Paleta Horizon OS Dark Nativo
        constexpr u32 CANVAS_BG       = RGBA(0x2D, 0x2D, 0x2D);
        constexpr u32 PANEL_BG        = RGBA(0x24, 0x24, 0x24);
        constexpr u32 CARD_IDLE       = RGBA(0x38, 0x38, 0x38);
        constexpr u32 CARD_FOCUS      = RGBA(0x40, 0x40, 0x40);
        constexpr u32 CARD_DIMMED     = RGBA(0x31, 0x31, 0x31);
        constexpr u32 CARD_HIGHLIGHT  = RGBA(0xFF, 0xFF, 0xFF, 26);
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
        constexpr u32 PURPLE_SOFT     = RGBA(0xA7, 0x8B, 0xFA);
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

    struct FocusLerp {
        float x = 0.0f;
        float y = 0.0f;
        float w = 0.0f;
        float h = 0.0f;
        bool initialized = false;

        void reset() noexcept {
            initialized = false;
        }

        void snap(const Rect& target) noexcept {
            x = static_cast<float>(target.x);
            y = static_cast<float>(target.y);
            w = static_cast<float>(target.w);
            h = static_cast<float>(target.h);
            initialized = true;
        }

        Rect update(const Rect& target) noexcept {
            if (!initialized || target.w <= 0 || target.h <= 0) {
                snap(target);
                return target;
            }
            // Interpolação exponencial (~75ms em 60 FPS)
            constexpr float kAlpha = 0.34f;
            x += (static_cast<float>(target.x) - x) * kAlpha;
            y += (static_cast<float>(target.y) - y) * kAlpha;
            w += (static_cast<float>(target.w) - w) * kAlpha;
            h += (static_cast<float>(target.h) - h) * kAlpha;
            return Rect{
                static_cast<int>(std::lround(x)),
                static_cast<int>(std::lround(y)),
                static_cast<int>(std::lround(w)),
                static_cast<int>(std::lround(h))
            };
        }
    };

    struct PressFlash {
        int targetId = -1;
        int framesLeft = 0;

        void trigger(int id) noexcept {
            targetId = id;
            framesLeft = 3;
        }

        void tick() noexcept {
            if (framesLeft > 0) {
                --framesLeft;
            }
            if (framesLeft == 0) {
                targetId = -1;
            }
        }

        u8 alphaFor(int id) const noexcept {
            if (id != targetId || framesLeft <= 0) return 0;
            return static_cast<u8>(framesLeft * 16);
        }
    };

    class Display {
    public:
        class ScopedRoundedClip {
        public:
            ScopedRoundedClip(Display& display, const Rect& bounds, int radius) noexcept
                : m_display(display),
                  m_prevHasClip(display.m_hasClip),
                  m_prevRect(display.m_clipRect),
                  m_prevRadius(display.m_clipRadius) {
                m_display.setRoundedClip(bounds, radius);
            }

            ~ScopedRoundedClip() {
                if (m_prevHasClip) {
                    m_display.setRoundedClip(m_prevRect, m_prevRadius);
                } else {
                    m_display.clearClip();
                }
            }

            ScopedRoundedClip(const ScopedRoundedClip&) = delete;
            ScopedRoundedClip& operator=(const ScopedRoundedClip&) = delete;

        private:
            Display& m_display;
            bool m_prevHasClip;
            Rect m_prevRect;
            int m_prevRadius;
        };

        Display()
            : m_initialized(false),
              m_width(1280),
              m_height(720),
              m_stride(1280),
              m_framebuffer(nullptr),
              m_isDocked(false),
              m_frameCounter(0),
              m_hasClip(false),
              m_clipRect{},
              m_clipRadius(0),
              m_staticCacheEnabled(true),
              m_staticDirty(true),
              m_staticKey(0),
              m_capturingStatic(false),
              m_savedFramebuffer(nullptr),
              m_savedStride(0),
              m_staticCacheHits(0),
              m_staticCacheMisses(0) {}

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
            m_mockBuffer.resize(static_cast<size_t>(m_width) * static_cast<size_t>(m_height));
            m_initialized = true;
#endif
            m_staticCache.resize(static_cast<size_t>(m_width) * static_cast<size_t>(m_height));
            m_staticDirty = true;
            m_font.init();
            return m_initialized;
        }

#ifndef __SWITCH__
        const std::vector<u32>& getMockBuffer() const noexcept { return m_mockBuffer; }
        void setResolution(u32 width, u32 height) {
            if (width == 0 || height == 0) return;
            m_width = width;
            m_height = height;
            m_stride = width;
            m_isDocked = (height >= 1080U);
            m_mockBuffer.resize(static_cast<size_t>(m_width) * static_cast<size_t>(m_height));
            m_staticCache.resize(static_cast<size_t>(m_width) * static_cast<size_t>(m_height));
            m_staticDirty = true;
            if (m_framebuffer) {
                m_framebuffer = m_mockBuffer.data();
            }
        }
#endif

        void cleanup() {
            m_font.close();
            m_staticCache.clear();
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
                m_staticCache.resize(static_cast<size_t>(m_width) * static_cast<size_t>(m_height));
                m_staticDirty = true;
            }
#endif
        }

        u32 getWidth() const noexcept { return m_width; }
        u32 getHeight() const noexcept { return m_height; }
        bool isDocked() const noexcept { return m_isDocked; }
        float getScale() const noexcept { return static_cast<float>(m_height) / 720.0f; }
        u64 getFrameCounter() const noexcept { return m_frameCounter; }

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

        void setRoundedClip(const Rect& bounds, int radius) noexcept {
            m_hasClip = true;
            m_clipRect = bounds;
            m_clipRadius = std::clamp(radius, 0, std::min(std::max(0, bounds.w / 2), std::max(0, bounds.h / 2)));
        }

        void clearClip() noexcept {
            m_hasClip = false;
            m_clipRect = Rect{};
            m_clipRadius = 0;
        }

        void markStaticDirty() noexcept { m_staticDirty = true; }
        void setStaticCacheEnabled(bool enabled) noexcept {
            if (m_staticCacheEnabled != enabled) {
                m_staticCacheEnabled = enabled;
                m_staticDirty = true;
            }
        }
        bool isStaticCacheEnabled() const noexcept { return m_staticCacheEnabled; }
        u64 getStaticCacheHits() const noexcept { return m_staticCacheHits; }
        u64 getStaticCacheMisses() const noexcept { return m_staticCacheMisses; }
        void resetStaticCacheStats() noexcept {
            m_staticCacheHits = 0;
            m_staticCacheMisses = 0;
        }

        bool beginStaticLayer(uint64_t stateKey) noexcept {
            if (!m_framebuffer || !m_staticCacheEnabled) {
                return true;
            }
            size_t needed = static_cast<size_t>(m_width) * static_cast<size_t>(m_height);
            if (m_staticCache.size() != needed) {
                return true;
            }
            if (!m_staticDirty && m_staticKey == stateKey) {
                blitStaticCacheToFramebuffer();
                ++m_staticCacheHits;
                return false;
            }

            m_savedFramebuffer = m_framebuffer;
            m_savedStride = m_stride;
            m_framebuffer = m_staticCache.data();
            m_stride = m_width;
            m_capturingStatic = true;
            ++m_staticCacheMisses;
            return true;
        }

        void endStaticLayer(uint64_t stateKey) noexcept {
            if (!m_capturingStatic) return;
            clearClip();
            m_framebuffer = m_savedFramebuffer;
            m_stride = m_savedStride;
            m_savedFramebuffer = nullptr;
            m_savedStride = 0;
            m_capturingStatic = false;
            m_staticDirty = false;
            m_staticKey = stateKey;
            blitStaticCacheToFramebuffer();
        }

        void startFrame() {
            ++m_frameCounter;
            clearClip();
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
            clearClip();
#ifdef __SWITCH__
            if (m_framebuffer) {
                framebufferEnd(&m_fb);
                m_framebuffer = nullptr;
            }
#endif
        }

        inline void setPixel(int x, int y, u32 color) noexcept {
            if (!m_framebuffer || x < 0 || x >= static_cast<int>(m_width) || y < 0 || y >= static_cast<int>(m_height)) return;
            if (m_hasClip) {
                int right = m_clipRect.x + m_clipRect.w;
                int bot = m_clipRect.y + m_clipRect.h;
                if (x < m_clipRect.x || x >= right || y < m_clipRect.y || y >= bot) return;
                if (m_clipRadius > 0) {
                    bool inLeft = (x < m_clipRect.x + m_clipRadius);
                    bool inRight = (x >= right - m_clipRadius);
                    if (inLeft || inRight) {
                        bool inTop = (y < m_clipRect.y + m_clipRadius);
                        bool inBot = (y >= bot - m_clipRadius);
                        if (inTop || inBot) {
                            int cx = inLeft ? (m_clipRect.x + m_clipRadius - x) : (x - (right - m_clipRadius) + 1);
                            int cy = inTop ? (m_clipRect.y + m_clipRadius - y) : (y - (bot - m_clipRadius) + 1);
                            if (cx * cx + cy * cy > m_clipRadius * m_clipRadius) return;
                        }
                    }
                }
            }

            u32 a = (color >> 24) & 0xFFU;
            if (a == 0U) return;

            u32* dst = &m_framebuffer[static_cast<size_t>(y) * m_stride + static_cast<size_t>(x)];
            if (a == 255U) {
                *dst = color;
                return;
            }

            u32 dstColor = *dst;
            u32 rb = (color & 0x00FF00FFU) * a + (dstColor & 0x00FF00FFU) * (255U - a);
            u32 g  = (color & 0x0000FF00U) * a + (dstColor & 0x0000FF00U) * (255U - a);
            *dst = ((rb >> 8) & 0x00FF00FFU) | ((g >> 8) & 0x0000FF00U) | 0xFF000000U;
        }

        inline void plotCoverage(int x, int y, u32 color, float cov) noexcept {
            if (cov <= 0.0f) return;
            float clamped = std::min(1.0f, cov);
            u32 baseA = (color >> 24) & 0xFFU;
            u32 outA = static_cast<u32>(std::lround(static_cast<float>(baseA) * clamped));
            if (outA == 0U) return;
            setPixel(x, y, (color & 0x00FFFFFFU) | (outA << 24));
        }

        void drawRect(int x, int y, int w, int h, u32 color) {
            if (!m_framebuffer || w <= 0 || h <= 0) return;
            int x1 = std::max(0, x);
            int y1 = std::max(0, y);
            int x2 = std::min(static_cast<int>(m_width), x + w);
            int y2 = std::min(static_cast<int>(m_height), y + h);
            if (m_hasClip) {
                x1 = std::max(x1, m_clipRect.x);
                y1 = std::max(y1, m_clipRect.y);
                x2 = std::min(x2, m_clipRect.x + m_clipRect.w);
                y2 = std::min(y2, m_clipRect.y + m_clipRect.h);
            }
            if (x1 >= x2 || y1 >= y2) return;

            u32 a = (color >> 24) & 0xFFU;
            if (a == 0U) return;

            if (a == 255U && (!m_hasClip || m_clipRadius == 0)) {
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

        // Primitivas SDF anti-aliased (zero alocações dinâmicas)
        void drawAACircle(float cx, float cy, float radius, u32 color) noexcept {
            if (!m_framebuffer || radius <= 0.0f || ((color >> 24) & 0xFFU) == 0U) return;
            int x1 = std::max(0, static_cast<int>(std::floor(cx - radius - 1.5f)));
            int y1 = std::max(0, static_cast<int>(std::floor(cy - radius - 1.5f)));
            int x2 = std::min(static_cast<int>(m_width) - 1, static_cast<int>(std::ceil(cx + radius + 1.5f)));
            int y2 = std::min(static_cast<int>(m_height) - 1, static_cast<int>(std::ceil(cy + radius + 1.5f)));

            for (int py = y1; py <= y2; ++py) {
                float dy = (static_cast<float>(py) + 0.5f) - cy;
                for (int px = x1; px <= x2; ++px) {
                    float dx = (static_cast<float>(px) + 0.5f) - cx;
                    float dist = std::sqrt(dx * dx + dy * dy) - radius;
                    float cov = std::clamp(0.5f - dist, 0.0f, 1.0f);
                    if (cov > 0.0f) plotCoverage(px, py, color, cov);
                }
            }
        }

        void drawAARing(float cx, float cy, float radius, float thickness, u32 color) noexcept {
            if (!m_framebuffer || radius <= 0.0f || thickness <= 0.0f || ((color >> 24) & 0xFFU) == 0U) return;
            float ht = thickness * 0.5f;
            float outer = radius + ht + 1.5f;
            int x1 = std::max(0, static_cast<int>(std::floor(cx - outer)));
            int y1 = std::max(0, static_cast<int>(std::floor(cy - outer)));
            int x2 = std::min(static_cast<int>(m_width) - 1, static_cast<int>(std::ceil(cx + outer)));
            int y2 = std::min(static_cast<int>(m_height) - 1, static_cast<int>(std::ceil(cy + outer)));

            for (int py = y1; py <= y2; ++py) {
                float dy = (static_cast<float>(py) + 0.5f) - cy;
                for (int px = x1; px <= x2; ++px) {
                    float dx = (static_cast<float>(px) + 0.5f) - cx;
                    float r = std::sqrt(dx * dx + dy * dy);
                    float d = std::abs(r - radius) - ht;
                    float cov = std::clamp(0.5f - d, 0.0f, 1.0f);
                    if (cov > 0.0f) plotCoverage(px, py, color, cov);
                }
            }
        }

        void drawAAArc(
            float cx,
            float cy,
            float radius,
            float thickness,
            float startRad,
            float endRad,
            u32 color
        ) noexcept {
            if (!m_framebuffer || radius <= 0.0f || thickness <= 0.0f || ((color >> 24) & 0xFFU) == 0U) return;
            constexpr float kPi = 3.14159265358979323846f;
            constexpr float kTwoPi = 2.0f * kPi;

            float ht = thickness * 0.5f;
            float outer = radius + ht + 1.5f;
            int x1 = std::max(0, static_cast<int>(std::floor(cx - outer)));
            int y1 = std::max(0, static_cast<int>(std::floor(cy - outer)));
            int x2 = std::min(static_cast<int>(m_width) - 1, static_cast<int>(std::ceil(cx + outer)));
            int y2 = std::min(static_cast<int>(m_height) - 1, static_cast<int>(std::ceil(cy + outer)));

            float midRad = (startRad + endRad) * 0.5f;
            float halfSpan = std::abs(endRad - startRad) * 0.5f;
            float sx0 = cx + radius * std::cos(startRad);
            float sy0 = cy + radius * std::sin(startRad);
            float sx1 = cx + radius * std::cos(endRad);
            float sy1 = cy + radius * std::sin(endRad);

            for (int py = y1; py <= y2; ++py) {
                float dy = (static_cast<float>(py) + 0.5f) - cy;
                for (int px = x1; px <= x2; ++px) {
                    float dx = (static_cast<float>(px) + 0.5f) - cx;
                    float ang = std::atan2(dy, dx);
                    float rel = std::fmod(ang - midRad + kPi, kTwoPi);
                    if (rel < 0.0f) rel += kTwoPi;
                    rel -= kPi;

                    float d = 0.0f;
                    if (std::abs(rel) <= halfSpan) {
                        float r = std::sqrt(dx * dx + dy * dy);
                        d = std::abs(r - radius) - ht;
                    } else {
                        float pxF = static_cast<float>(px) + 0.5f;
                        float pyF = static_cast<float>(py) + 0.5f;
                        float d0 = std::sqrt((pxF - sx0) * (pxF - sx0) + (pyF - sy0) * (pyF - sy0));
                        float d1 = std::sqrt((pxF - sx1) * (pxF - sx1) + (pyF - sy1) * (pyF - sy1));
                        d = std::min(d0, d1) - ht;
                    }
                    float cov = std::clamp(0.5f - d, 0.0f, 1.0f);
                    if (cov > 0.0f) plotCoverage(px, py, color, cov);
                }
            }
        }

        void drawAACapsule(float x0, float y0, float x1, float y1, float halfThick, u32 color) noexcept {
            if (!m_framebuffer || halfThick <= 0.0f || ((color >> 24) & 0xFFU) == 0U) return;
            float pad = halfThick + 1.5f;
            int minX = std::max(0, static_cast<int>(std::floor(std::min(x0, x1) - pad)));
            int minY = std::max(0, static_cast<int>(std::floor(std::min(y0, y1) - pad)));
            int maxX = std::min(static_cast<int>(m_width) - 1, static_cast<int>(std::ceil(std::max(x0, x1) + pad)));
            int maxY = std::min(static_cast<int>(m_height) - 1, static_cast<int>(std::ceil(std::max(y0, y1) + pad)));

            float segDx = x1 - x0;
            float segDy = y1 - y0;
            float len2 = segDx * segDx + segDy * segDy;

            for (int py = minY; py <= maxY; ++py) {
                float pxf = 0.0f;
                float pyf = static_cast<float>(py) + 0.5f;
                for (int px = minX; px <= maxX; ++px) {
                    pxf = static_cast<float>(px) + 0.5f;
                    float t = (len2 > 1e-5f) ? std::clamp(((pxf - x0) * segDx + (pyf - y0) * segDy) / len2, 0.0f, 1.0f) : 0.0f;
                    float cx = x0 + t * segDx;
                    float cy = y0 + t * segDy;
                    float d = std::sqrt((pxf - cx) * (pxf - cx) + (pyf - cy) * (pyf - cy)) - halfThick;
                    float cov = std::clamp(0.5f - d, 0.0f, 1.0f);
                    if (cov > 0.0f) plotCoverage(px, py, color, cov);
                }
            }
        }

        void drawAATriangle(float x0, float y0, float x1, float y1, float x2, float y2, u32 color) noexcept {
            if (!m_framebuffer || ((color >> 24) & 0xFFU) == 0U) return;
            int minX = std::max(0, static_cast<int>(std::floor(std::min({x0, x1, x2}) - 1.5f)));
            int minY = std::max(0, static_cast<int>(std::floor(std::min({y0, y1, y2}) - 1.5f)));
            int maxX = std::min(static_cast<int>(m_width) - 1, static_cast<int>(std::ceil(std::max({x0, x1, x2}) + 1.5f)));
            int maxY = std::min(static_cast<int>(m_height) - 1, static_cast<int>(std::ceil(std::max({y0, y1, y2}) + 1.5f)));

            auto edgeDist2 = [](float px, float py, float ax, float ay, float bx, float by) -> float {
                float dx = bx - ax;
                float dy = by - ay;
                float l2 = dx * dx + dy * dy;
                float t = (l2 > 1e-5f) ? std::clamp(((px - ax) * dx + (py - ay) * dy) / l2, 0.0f, 1.0f) : 0.0f;
                float rx = px - (ax + t * dx);
                float ry = py - (ay + t * dy);
                return rx * rx + ry * ry;
            };

            auto crossSign = [](float px, float py, float ax, float ay, float bx, float by) -> float {
                return (px - bx) * (ay - by) - (ax - bx) * (py - by);
            };

            for (int py = minY; py <= maxY; ++py) {
                float pyf = static_cast<float>(py) + 0.5f;
                for (int px = minX; px <= maxX; ++px) {
                    float pxf = static_cast<float>(px) + 0.5f;
                    float c0 = crossSign(pxf, pyf, x0, y0, x1, y1);
                    float c1 = crossSign(pxf, pyf, x1, y1, x2, y2);
                    float c2 = crossSign(pxf, pyf, x2, y2, x0, y0);
                    bool hasNeg = (c0 < 0.0f) || (c1 < 0.0f) || (c2 < 0.0f);
                    bool hasPos = (c0 > 0.0f) || (c1 > 0.0f) || (c2 > 0.0f);
                    bool inside = !(hasNeg && hasPos);

                    float d2 = std::min({
                        edgeDist2(pxf, pyf, x0, y0, x1, y1),
                        edgeDist2(pxf, pyf, x1, y1, x2, y2),
                        edgeDist2(pxf, pyf, x2, y2, x0, y0)
                    });
                    float sd = (inside ? -1.0f : 1.0f) * std::sqrt(d2);
                    float cov = std::clamp(0.5f - sd, 0.0f, 1.0f);
                    if (cov > 0.0f) plotCoverage(px, py, color, cov);
                }
            }
        }

        void drawAARoundedBox(float x, float y, float w, float h, float radius, u32 color) noexcept {
            if (!m_framebuffer || w <= 0.0f || h <= 0.0f || ((color >> 24) & 0xFFU) == 0U) return;
            float hx = w * 0.5f;
            float hy = h * 0.5f;
            float r = std::clamp(radius, 0.0f, std::min(hx, hy));
            float cx = x + hx;
            float cy = y + hy;
            float ix = hx - r;
            float iy = hy - r;

            int minX = std::max(0, static_cast<int>(std::floor(x - 1.5f)));
            int minY = std::max(0, static_cast<int>(std::floor(y - 1.5f)));
            int maxX = std::min(static_cast<int>(m_width) - 1, static_cast<int>(std::ceil(x + w + 1.5f)));
            int maxY = std::min(static_cast<int>(m_height) - 1, static_cast<int>(std::ceil(y + h + 1.5f)));

            for (int py = minY; py <= maxY; ++py) {
                float qy = std::abs((static_cast<float>(py) + 0.5f) - cy) - iy;
                for (int px = minX; px <= maxX; ++px) {
                    float qx = std::abs((static_cast<float>(px) + 0.5f) - cx) - ix;
                    float ox = std::max(qx, 0.0f);
                    float oy = std::max(qy, 0.0f);
                    float sd = std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
                    float cov = std::clamp(0.5f - sd, 0.0f, 1.0f);
                    if (cov > 0.0f) plotCoverage(px, py, color, cov);
                }
            }
        }

        void drawAARoundedBoxOutline(float x, float y, float w, float h, float radius, float thickness, u32 color) noexcept {
            if (!m_framebuffer || w <= 0.0f || h <= 0.0f || thickness <= 0.0f || ((color >> 24) & 0xFFU) == 0U) return;
            float hx = w * 0.5f;
            float hy = h * 0.5f;
            float r = std::clamp(radius, 0.0f, std::min(hx, hy));
            float cx = x + hx;
            float cy = y + hy;
            float ix = hx - r;
            float iy = hy - r;
            float ht = thickness * 0.5f;

            int minX = std::max(0, static_cast<int>(std::floor(x - 1.5f)));
            int minY = std::max(0, static_cast<int>(std::floor(y - 1.5f)));
            int maxX = std::min(static_cast<int>(m_width) - 1, static_cast<int>(std::ceil(x + w + 1.5f)));
            int maxY = std::min(static_cast<int>(m_height) - 1, static_cast<int>(std::ceil(y + h + 1.5f)));

            for (int py = minY; py <= maxY; ++py) {
                float qy = std::abs((static_cast<float>(py) + 0.5f) - cy) - iy;
                for (int px = minX; px <= maxX; ++px) {
                    float qx = std::abs((static_cast<float>(px) + 0.5f) - cx) - ix;
                    float ox = std::max(qx, 0.0f);
                    float oy = std::max(qy, 0.0f);
                    float sd = std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - r;
                    float ringDist = std::abs(sd + ht) - ht;
                    float cov = std::clamp(0.5f - ringDist, 0.0f, 1.0f);
                    if (cov > 0.0f) plotCoverage(px, py, color, cov);
                }
            }
        }

        void drawFocusBorder(int x, int y, int w, int h, int radius) {
            int thickness = std::max(3, s(3));
            drawRoundedRectOutline(x, y, w, h, radius, thickness, getFocusPulseColor());
        }

        void drawElevatedSurface(
            int x,
            int y,
            int w,
            int h,
            int radius,
            bool focused,
            bool dimmed = false,
            u8 flashAlpha = 0
        ) {
            u32 bg = focused ? Colors::CARD_FOCUS : (dimmed ? Colors::CARD_DIMMED : Colors::CARD_IDLE);
            drawRoundedRect(x, y, w, h, radius, bg);
            drawRoundedRectOutline(x, y, w, h, radius, sMin1(1), Colors::DIVIDER);
            if (focused && w > 2 * radius) {
                drawRect(x + radius, y + sMin1(1), w - 2 * radius, sMin1(1), Colors::CARD_HIGHLIGHT);
            }
            if (flashAlpha > 0) {
                drawAARoundedBox(
                    static_cast<float>(x), static_cast<float>(y),
                    static_cast<float>(w), static_cast<float>(h),
                    static_cast<float>(radius), withAlpha(Colors::TEXT_PRIMARY, flashAlpha)
                );
            }
        }

        void drawProgressBarWithShimmer(int x, int y, int w, int h, int radius, float fraction, u32 fillColor) {
            drawRoundedRect(x, y, w, h, radius, Colors::PANEL_BG);
            drawRoundedRectOutline(x, y, w, h, radius, sMin1(1), Colors::DIVIDER);

            float f = std::clamp(fraction, 0.0f, 1.0f);
            int fillW = static_cast<int>(std::lround(static_cast<float>(w) * f));
            if (fillW <= 0) return;

            int clampedW = std::max(h, fillW);
            drawRoundedRect(x, y, clampedW, h, radius, fillColor);

            ScopedRoundedClip clip(*this, Rect{x, y, clampedW, h}, radius);
            int bandW = s(44);
            int cycle = w + bandW * 2;
            int offset = static_cast<int>((m_frameCounter * static_cast<u64>(sMin1(6))) % static_cast<u64>(std::max(1, cycle)));
            int sx = x - bandW + offset;
            float slope = static_cast<float>(h) * 0.45f;
            for (int dy = 0; dy < h; ++dy) {
                int rx = sx + static_cast<int>(std::lround(slope * (static_cast<float>(h - dy) / static_cast<float>(std::max(1, h)))));
                drawRect(rx, y + dy, bandW, 1, withAlpha(Colors::TEXT_PRIMARY, 42));
            }
        }

        void drawPulsingStatusDot(int cx, int cy, int dotR, bool connected) {
            if (connected) {
                float t = 0.5f + 0.5f * std::sin(static_cast<float>(m_frameCounter) * 0.075f);
                float haloR = static_cast<float>(dotR) * (1.45f + 0.55f * t);
                u8 haloA = static_cast<u8>(std::lround(96.0f - 56.0f * t));
                drawAARing(
                    static_cast<float>(cx),
                    static_cast<float>(cy),
                    haloR,
                    static_cast<float>(sMin1(1)) * 1.4f,
                    withAlpha(Colors::SUCCESS_ICON, haloA)
                );
            }
            drawAACircle(
                static_cast<float>(cx),
                static_cast<float>(cy),
                static_cast<float>(dotR),
                connected ? Colors::SUCCESS_ICON : Colors::ERROR
            );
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
                                u32 baseA = (color >> 24) & 0xFFU;
                                u32 outA = (baseA * static_cast<u32>(alpha)) / 255U;
                                if (outA > 0U) {
                                    setPixel(drawX + gx, drawY + gy, (color & 0x00FFFFFFU) | (outA << 24));
                                }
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
            drawAACircle(static_cast<float>(cx), static_cast<float>(cy), static_cast<float>(radius), color);
        }

        int drawButtonGlyph(int x, int centerY, std::string_view btn, int radius) {
            int fontH = std::max(10, (radius * 12) / 10);
            int textW = m_font.measureTextWidth(btn, fontH);
            int minW = radius * 2;
            int w = std::max(minW, textW + radius);
            int h = radius * 2;
            int y = centerY - radius;

            drawAARoundedBox(static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h), static_cast<float>(radius), Colors::BADGE_BG);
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

    private:
        void blitStaticCacheToFramebuffer() noexcept {
            if (!m_framebuffer || m_staticCache.empty()) return;
            if (m_stride == m_width) {
                std::memcpy(m_framebuffer, m_staticCache.data(), m_staticCache.size() * sizeof(u32));
            } else {
                size_t rowBytes = static_cast<size_t>(m_width) * sizeof(u32);
                for (u32 y = 0; y < m_height; ++y) {
                    std::memcpy(
                        m_framebuffer + static_cast<size_t>(y) * m_stride,
                        m_staticCache.data() + static_cast<size_t>(y) * m_width,
                        rowBytes
                    );
                }
            }
        }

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
        bool m_hasClip;
        Rect m_clipRect;
        int m_clipRadius;
        std::vector<u32> m_staticCache;
        bool m_staticCacheEnabled;
        bool m_staticDirty;
        uint64_t m_staticKey;
        bool m_capturingStatic;
        u32* m_savedFramebuffer;
        u32 m_savedStride;
        u64 m_staticCacheHits;
        u64 m_staticCacheMisses;
        FontRenderer m_font;
    };

} // namespace UI
