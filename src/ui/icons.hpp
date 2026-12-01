#pragma once
#include "renderer2d.hpp"

namespace UI::Icons {

    // Ações de Nuvem & Rede
    void drawCloudUpload(Display& d, int cx, int cy, int size, u32 color, u32 cutoutColor = Colors::PANEL_BG);
    void drawCloudDownload(Display& d, int cx, int cy, int size, u32 color, u32 cutoutColor = Colors::PANEL_BG);
    void drawCloudCheck(Display& d, int cx, int cy, int size, u32 color);
    void drawRefreshCircular(Display& d, int cx, int cy, int size, u32 color);
    void drawWifiSignal(Display& d, int cx, int cy, int size, u32 color);
    void drawApiLink(Display& d, int cx, int cy, int size, u32 color);

    // Navegação & Controles
    void drawChevronUp(Display& d, int cx, int cy, int size, u32 color);
    void drawChevronDown(Display& d, int cx, int cy, int size, u32 color);
    void drawChevronRight(Display& d, int cx, int cy, int size, u32 color);
    void drawArrowRight(Display& d, int cx, int cy, int size, u32 color);
    void drawGamepad(Display& d, int cx, int cy, int size, u32 color, u32 cutoutColor = Colors::PANEL_BG);

    // Status & Segurança
    void drawCheckCircle(Display& d, int cx, int cy, int size, u32 color);
    void drawShieldCheck(Display& d, int cx, int cy, int size, u32 color);
    void drawClock(Display& d, int cx, int cy, int size, u32 color);
    void drawWarningTriangle(Display& d, int cx, int cy, int size, u32 color);
    void drawSparklePlus(Display& d, int cx, int cy, int size, u32 color);

    // Entidades & Diagnóstico
    void drawUserAvatar(Display& d, int cx, int cy, int size, u32 color);
    void drawFolder(Display& d, int cx, int cy, int size, u32 color);
    void drawPackageUpdate(Display& d, int cx, int cy, int size, u32 color);
    void drawMonitor(Display& d, int cx, int cy, int size, u32 color);
    void drawLayers(Display& d, int cx, int cy, int size, u32 color);
    void drawTagVersion(Display& d, int cx, int cy, int size, u32 color);
    void drawGoogleDrive(Display& d, int cx, int cy, int size);

} // namespace UI::Icons
