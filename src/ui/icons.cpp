#include "icons.hpp"
#include <algorithm>
#include <cmath>

namespace UI::Icons {

    namespace {
        struct Grid {
            float ox;
            float oy;
            float u;

            Grid(int cx, int cy, int size) noexcept
                : ox(static_cast<float>(cx) - static_cast<float>(size) * 0.5f),
                  oy(static_cast<float>(cy) - static_cast<float>(size) * 0.5f),
                  u(static_cast<float>(size) / 24.0f) {}

            float x(float gx) const noexcept { return ox + gx * u; }
            float y(float gy) const noexcept { return oy + gy * u; }
            float s(float len) const noexcept { return len * u; }
            float stroke(float units) const noexcept { return std::max(1.1f, units * u); }
            float halfStroke(float units) const noexcept { return std::max(0.65f, (units * u) * 0.5f); }
        };

        constexpr float kPi = 3.14159265358979323846f;

        void drawCloudShapeFilled(Display& d, const Grid& g, u32 color) noexcept {
            d.drawAACircle(g.x(7.2f), g.y(13.2f), g.s(4.3f), color);
            d.drawAACircle(g.x(12.2f), g.y(9.6f), g.s(5.4f), color);
            d.drawAACircle(g.x(16.8f), g.y(13.4f), g.s(3.9f), color);
            d.drawAARoundedBox(g.x(3.0f), g.y(11.6f), g.s(17.7f), g.s(6.0f), g.s(3.0f), color);
        }

        void drawCloudShapeStroked(Display& d, const Grid& g, u32 color, float strokeUnits) noexcept {
            float t = g.stroke(strokeUnits);
            float ht = t * 0.5f;
            d.drawAAArc(g.x(7.4f), g.y(13.3f), g.s(4.2f), t, 0.5f * kPi, 1.38f * kPi, color);
            d.drawAAArc(g.x(12.2f), g.y(9.8f), g.s(5.2f), t, 1.08f * kPi, 1.92f * kPi, color);
            d.drawAAArc(g.x(16.7f), g.y(13.5f), g.s(3.8f), t, -0.35f * kPi, 0.5f * kPi, color);
            d.drawAACapsule(g.x(7.4f), g.y(17.5f), g.x(16.7f), g.y(17.3f), ht, color);
        }
    } // namespace

    void drawCloudUpload(Display& d, int cx, int cy, int size, u32 color, u32 cutoutColor) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        u8 alpha = static_cast<u8>((color >> 24) & 0xFFU);

        if (alpha < 245U) {
            drawCloudShapeStroked(d, g, color, 1.8f);
            float ht = g.halfStroke(1.9f);
            d.drawAACapsule(g.x(12.0f), g.y(10.5f), g.x(12.0f), g.y(16.2f), ht, color);
            d.drawAACapsule(g.x(9.4f), g.y(13.0f), g.x(12.0f), g.y(10.2f), ht, color);
            d.drawAACapsule(g.x(14.6f), g.y(13.0f), g.x(12.0f), g.y(10.2f), ht, color);
            return;
        }

        drawCloudShapeFilled(d, g, color);
        float ht = g.halfStroke(2.1f);
        d.drawAACapsule(g.x(12.0f), g.y(10.8f), g.x(12.0f), g.y(16.2f), ht, cutoutColor);
        d.drawAACapsule(g.x(9.3f), g.y(13.1f), g.x(12.0f), g.y(10.3f), ht, cutoutColor);
        d.drawAACapsule(g.x(14.7f), g.y(13.1f), g.x(12.0f), g.y(10.3f), ht, cutoutColor);
    }

    void drawCloudDownload(Display& d, int cx, int cy, int size, u32 color, u32 cutoutColor) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        u8 alpha = static_cast<u8>((color >> 24) & 0xFFU);

        if (alpha < 245U) {
            drawCloudShapeStroked(d, g, color, 1.8f);
            float ht = g.halfStroke(1.9f);
            d.drawAACapsule(g.x(12.0f), g.y(10.2f), g.x(12.0f), g.y(15.9f), ht, color);
            d.drawAACapsule(g.x(9.4f), g.y(13.4f), g.x(12.0f), g.y(16.1f), ht, color);
            d.drawAACapsule(g.x(14.6f), g.y(13.4f), g.x(12.0f), g.y(16.1f), ht, color);
            return;
        }

        drawCloudShapeFilled(d, g, color);
        float ht = g.halfStroke(2.1f);
        d.drawAACapsule(g.x(12.0f), g.y(10.0f), g.x(12.0f), g.y(15.6f), ht, cutoutColor);
        d.drawAACapsule(g.x(9.3f), g.y(13.2f), g.x(12.0f), g.y(16.0f), ht, cutoutColor);
        d.drawAACapsule(g.x(14.7f), g.y(13.2f), g.x(12.0f), g.y(16.0f), ht, cutoutColor);
    }

    void drawCloudCheck(Display& d, int cx, int cy, int size, u32 color) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        drawCloudShapeStroked(d, g, color, 2.0f);
        float ht = g.halfStroke(2.0f);
        d.drawAACapsule(g.x(9.4f), g.y(13.5f), g.x(11.4f), g.y(15.4f), ht, color);
        d.drawAACapsule(g.x(11.4f), g.y(15.4f), g.x(15.2f), g.y(11.4f), ht, color);
    }

    void drawRefreshCircular(Display& d, int cx, int cy, int size, u32 color) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        float t = g.stroke(2.2f);
        d.drawAAArc(g.x(12.0f), g.y(12.0f), g.s(7.4f), t, -0.35f * kPi, 1.25f * kPi, color);
        d.drawAATriangle(
            g.x(16.8f), g.y(4.2f),
            g.x(19.6f), g.y(9.2f),
            g.x(14.0f), g.y(8.8f),
            color
        );
    }

    void drawWifiSignal(Display& d, int cx, int cy, int size, u32 color) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        float t = g.stroke(2.1f);
        float ox = g.x(12.0f);
        float oy = g.y(18.2f);
        d.drawAAArc(ox, oy, g.s(11.4f), t, -0.76f * kPi, -0.24f * kPi, color);
        d.drawAAArc(ox, oy, g.s(7.6f), t, -0.76f * kPi, -0.24f * kPi, color);
        d.drawAAArc(ox, oy, g.s(3.9f), t, -0.76f * kPi, -0.24f * kPi, color);
        d.drawAACircle(ox, oy, g.s(1.6f), color);
    }

    void drawApiLink(Display& d, int cx, int cy, int size, u32 color) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        float ht = g.halfStroke(2.2f);
        d.drawAAArc(g.x(8.6f), g.y(15.4f), g.s(3.8f), g.stroke(2.1f), 0.2f * kPi, 1.3f * kPi, color);
        d.drawAAArc(g.x(15.4f), g.y(8.6f), g.s(3.8f), g.stroke(2.1f), -0.8f * kPi, 0.3f * kPi, color);
        d.drawAACapsule(g.x(9.4f), g.y(14.6f), g.x(14.6f), g.y(9.4f), ht, color);
    }

    void drawChevronUp(Display& d, int cx, int cy, int size, u32 color) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        float ht = g.halfStroke(2.4f);
        d.drawAACapsule(g.x(6.2f), g.y(14.8f), g.x(12.0f), g.y(8.8f), ht, color);
        d.drawAACapsule(g.x(12.0f), g.y(8.8f), g.x(17.8f), g.y(14.8f), ht, color);
    }

    void drawChevronDown(Display& d, int cx, int cy, int size, u32 color) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        float ht = g.halfStroke(2.4f);
        d.drawAACapsule(g.x(6.2f), g.y(9.2f), g.x(12.0f), g.y(15.2f), ht, color);
        d.drawAACapsule(g.x(12.0f), g.y(15.2f), g.x(17.8f), g.y(9.2f), ht, color);
    }

    void drawChevronRight(Display& d, int cx, int cy, int size, u32 color) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        float ht = g.halfStroke(2.4f);
        d.drawAACapsule(g.x(9.2f), g.y(6.2f), g.x(15.2f), g.y(12.0f), ht, color);
        d.drawAACapsule(g.x(15.2f), g.y(12.0f), g.x(9.2f), g.y(17.8f), ht, color);
    }

    void drawArrowRight(Display& d, int cx, int cy, int size, u32 color) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        float ht = g.halfStroke(2.3f);
        d.drawAACapsule(g.x(4.6f), g.y(12.0f), g.x(18.6f), g.y(12.0f), ht, color);
        d.drawAACapsule(g.x(13.4f), g.y(6.8f), g.x(19.0f), g.y(12.0f), ht, color);
        d.drawAACapsule(g.x(19.0f), g.y(12.0f), g.x(13.4f), g.y(17.2f), ht, color);
    }

    void drawGamepad(Display& d, int cx, int cy, int size, u32 color, u32 cutoutColor) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        d.drawAARoundedBox(g.x(2.2f), g.y(6.2f), g.s(19.6f), g.s(11.6f), g.s(4.2f), color);

        float dThick = g.halfStroke(1.9f);
        d.drawAACapsule(g.x(5.8f), g.y(12.0f), g.x(9.2f), g.y(12.0f), dThick, cutoutColor);
        d.drawAACapsule(g.x(7.5f), g.y(10.3f), g.x(7.5f), g.y(13.7f), dThick, cutoutColor);

        float btnR = std::max(0.85f, g.s(1.05f));
        d.drawAACircle(g.x(16.4f), g.y(10.2f), btnR, Colors::WARNING);
        d.drawAACircle(g.x(16.4f), g.y(13.8f), btnR, Colors::SUCCESS_ICON);
        d.drawAACircle(g.x(14.6f), g.y(12.0f), btnR, Colors::ACTION_CLOUD);
        d.drawAACircle(g.x(18.2f), g.y(12.0f), btnR, Colors::ERROR);
    }

    void drawCheckCircle(Display& d, int cx, int cy, int size, u32 color) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        d.drawAARing(g.x(12.0f), g.y(12.0f), g.s(8.6f), g.stroke(2.0f), color);
        float ht = g.halfStroke(2.1f);
        d.drawAACapsule(g.x(8.2f), g.y(12.2f), g.x(10.8f), g.y(14.8f), ht, color);
        d.drawAACapsule(g.x(10.8f), g.y(14.8f), g.x(15.8f), g.y(9.4f), ht, color);
    }

    void drawShieldCheck(Display& d, int cx, int cy, int size, u32 color) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        float ht = g.halfStroke(2.0f);
        d.drawAACapsule(g.x(12.0f), g.y(3.4f), g.x(5.2f), g.y(6.2f), ht, color);
        d.drawAACapsule(g.x(12.0f), g.y(3.4f), g.x(18.8f), g.y(6.2f), ht, color);
        d.drawAACapsule(g.x(5.2f), g.y(6.2f), g.x(5.6f), g.y(13.2f), ht, color);
        d.drawAACapsule(g.x(18.8f), g.y(6.2f), g.x(18.4f), g.y(13.2f), ht, color);
        d.drawAACapsule(g.x(5.6f), g.y(13.2f), g.x(12.0f), g.y(20.6f), ht, color);
        d.drawAACapsule(g.x(18.4f), g.y(13.2f), g.x(12.0f), g.y(20.6f), ht, color);

        d.drawAACapsule(g.x(8.8f), g.y(12.2f), g.x(11.1f), g.y(14.6f), ht, color);
        d.drawAACapsule(g.x(11.1f), g.y(14.6f), g.x(15.4f), g.y(9.8f), ht, color);
    }

    void drawClock(Display& d, int cx, int cy, int size, u32 color) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        d.drawAARing(g.x(12.0f), g.y(12.0f), g.s(8.6f), g.stroke(2.0f), color);
        float ht = g.halfStroke(2.0f);
        d.drawAACapsule(g.x(12.0f), g.y(7.4f), g.x(12.0f), g.y(12.2f), ht, color);
        d.drawAACapsule(g.x(12.0f), g.y(12.2f), g.x(15.6f), g.y(14.4f), ht, color);
    }

    void drawWarningTriangle(Display& d, int cx, int cy, int size, u32 color) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        float ht = g.halfStroke(2.0f);
        d.drawAACapsule(g.x(12.0f), g.y(4.0f), g.x(3.8f), g.y(19.2f), ht, color);
        d.drawAACapsule(g.x(12.0f), g.y(4.0f), g.x(20.2f), g.y(19.2f), ht, color);
        d.drawAACapsule(g.x(3.8f), g.y(19.2f), g.x(20.2f), g.y(19.2f), ht, color);

        d.drawAACapsule(g.x(12.0f), g.y(9.6f), g.x(12.0f), g.y(13.8f), ht, color);
        d.drawAACircle(g.x(12.0f), g.y(16.6f), std::max(0.85f, g.s(1.1f)), color);
    }

    void drawSparklePlus(Display& d, int cx, int cy, int size, u32 color) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        float cX = g.x(10.6f);
        float cY = g.y(12.4f);
        d.drawAATriangle(cX, g.y(4.4f), g.x(8.6f), cY, g.x(12.6f), cY, color);
        d.drawAATriangle(cX, g.y(20.4f), g.x(8.6f), cY, g.x(12.6f), cY, color);
        d.drawAATriangle(g.x(2.8f), cY, cX, g.y(10.4f), cX, g.y(14.4f), color);
        d.drawAATriangle(g.x(18.4f), cY, cX, g.y(10.4f), cX, g.y(14.4f), color);

        float ht = g.halfStroke(1.8f);
        d.drawAACapsule(g.x(18.2f), g.y(4.2f), g.x(18.2f), g.y(8.4f), ht, color);
        d.drawAACapsule(g.x(16.1f), g.y(6.3f), g.x(20.3f), g.y(6.3f), ht, color);
    }

    void drawUserAvatar(Display& d, int cx, int cy, int size, u32 color) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        d.drawAACircle(g.x(12.0f), g.y(8.0f), g.s(3.6f), color);
        d.drawAAArc(g.x(12.0f), g.y(20.2f), g.s(6.4f), g.stroke(2.2f), 1.12f * kPi, 1.88f * kPi, color);
    }

    void drawFolder(Display& d, int cx, int cy, int size, u32 color) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        float t = g.stroke(2.0f);
        d.drawAARoundedBoxOutline(g.x(3.0f), g.y(7.2f), g.s(18.0f), g.s(12.6f), g.s(2.4f), t, color);
        d.drawAARoundedBox(g.x(3.2f), g.y(4.8f), g.s(8.0f), g.s(3.6f), g.s(1.4f), color);
    }

    void drawPackageUpdate(Display& d, int cx, int cy, int size, u32 color) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        float t = g.stroke(2.0f);
        float ht = t * 0.5f;
        d.drawAARoundedBoxOutline(g.x(4.0f), g.y(8.6f), g.s(16.0f), g.s(11.6f), g.s(2.2f), t, color);
        d.drawAACapsule(g.x(12.0f), g.y(3.4f), g.x(12.0f), g.y(15.2f), ht, color);
        d.drawAACapsule(g.x(8.6f), g.y(12.0f), g.x(12.0f), g.y(15.5f), ht, color);
        d.drawAACapsule(g.x(15.4f), g.y(12.0f), g.x(12.0f), g.y(15.5f), ht, color);
    }

    void drawMonitor(Display& d, int cx, int cy, int size, u32 color) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        float t = g.stroke(2.0f);
        float ht = t * 0.5f;
        d.drawAARoundedBoxOutline(g.x(3.0f), g.y(4.2f), g.s(18.0f), g.s(12.2f), g.s(2.0f), t, color);
        d.drawAACapsule(g.x(12.0f), g.y(16.6f), g.x(12.0f), g.y(19.8f), ht, color);
        d.drawAACapsule(g.x(8.0f), g.y(20.0f), g.x(16.0f), g.y(20.0f), ht, color);
    }

    void drawLayers(Display& d, int cx, int cy, int size, u32 color) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        float ht = g.halfStroke(1.9f);
        // Camada superior (losango fechado)
        d.drawAACapsule(g.x(12.0f), g.y(3.8f), g.x(4.0f), g.y(8.0f), ht, color);
        d.drawAACapsule(g.x(12.0f), g.y(3.8f), g.x(20.0f), g.y(8.0f), ht, color);
        d.drawAACapsule(g.x(4.0f), g.y(8.0f), g.x(12.0f), g.y(12.0f), ht, color);
        d.drawAACapsule(g.x(20.0f), g.y(8.0f), g.x(12.0f), g.y(12.0f), ht, color);
        // Camada do meio
        d.drawAACapsule(g.x(4.0f), g.y(12.2f), g.x(12.0f), g.y(16.2f), ht, color);
        d.drawAACapsule(g.x(20.0f), g.y(12.2f), g.x(12.0f), g.y(16.2f), ht, color);
        // Camada inferior
        d.drawAACapsule(g.x(4.0f), g.y(16.2f), g.x(12.0f), g.y(20.2f), ht, color);
        d.drawAACapsule(g.x(20.0f), g.y(16.2f), g.x(12.0f), g.y(20.2f), ht, color);
    }

    void drawTagVersion(Display& d, int cx, int cy, int size, u32 color) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        float ht = g.halfStroke(2.0f);
        d.drawAACapsule(g.x(4.0f), g.y(4.0f), g.x(11.6f), g.y(4.0f), ht, color);
        d.drawAACapsule(g.x(4.0f), g.y(4.0f), g.x(4.0f), g.y(11.6f), ht, color);
        d.drawAACapsule(g.x(11.6f), g.y(4.0f), g.x(20.0f), g.y(12.4f), ht, color);
        d.drawAACapsule(g.x(4.0f), g.y(11.6f), g.x(12.4f), g.y(20.0f), ht, color);
        d.drawAACapsule(g.x(20.0f), g.y(12.4f), g.x(12.4f), g.y(20.0f), ht, color);
        d.drawAACircle(g.x(8.2f), g.y(8.2f), std::max(0.85f, g.s(1.2f)), color);
    }

    void drawGoogleDrive(Display& d, int cx, int cy, int size) {
        if (size <= 0) return;
        Grid g(cx, cy, size);
        float ht = g.halfStroke(3.6f);
        d.drawAACapsule(g.x(12.0f), g.y(5.0f), g.x(18.6f), g.y(16.4f), ht, Colors::DRIVE_YELLOW);
        d.drawAACapsule(g.x(5.4f), g.y(16.8f), g.x(18.6f), g.y(16.8f), ht, Colors::DRIVE_GREEN);
        d.drawAACapsule(g.x(11.6f), g.y(5.0f), g.x(5.2f), g.y(16.4f), ht, Colors::DRIVE_BLUE);
    }

} // namespace UI::Icons
