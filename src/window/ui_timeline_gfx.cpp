#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/timeline_selection_grid.hpp"

namespace mikudancestudio {

void TimelineDrawTicks(int frameOffset, int width) {
    auto* audio = g_Block->Audio();
    if (!audio || !audio->timelineDC)
        return;
    const HDC strip = audio->timelineDC;
    const int right = width - 10;
    const auto oldPen = SelectObject(strip, GetStockObject(WHITE_PEN));
    const auto oldBrush = SelectObject(strip, GetStockObject(WHITE_BRUSH));
    const auto background = CreateSolidBrush(RGB(0x23, 0x23, 0x26));
    SelectObject(strip, background);
    Rectangle(strip, 0, 0, right, 50);
    SelectObject(strip, oldBrush);
    DeleteObject(background);

    const auto bars = CreatePen(PS_SOLID, 1, RGB(0x2D, 0xD4, 0xBF));
    SelectObject(strip, bars);
    int column = 13 * frameOffset - 101;
    for (int x = 0; x < right; ++x, ++column) {
        if (column < 0 || column >= audio->waveformColumns)
            continue;
        MoveToEx(strip, x, static_cast<signed char>(audio->waveformMax[column]), nullptr);
        LineTo(strip, x, static_cast<signed char>(audio->waveformMin[column]));
    }
    const auto center = CreatePen(PS_SOLID, 1, RGB(0x55, 0x55, 0x5E));
    SelectObject(strip, center);
    DeleteObject(bars);
    MoveToEx(strip, 0, 25, nullptr);
    LineTo(strip, right, 25);
    SelectObject(strip, oldPen);
    DeleteObject(center);
    SelectObject(strip, oldBrush);

    // The strip bitmap is only blitted by WM_PAINT inside its invalid
    // region, and the strip now sits at TimelineOriginY()..+50 (see
    // HandleWindowPaint). Callers still invalidate the pre-stacked
    // layout rectangle (y 95..146, or an empty rect in CenterTimeline),
    // which no longer covers the strip: the redrawn waveform stayed
    // clipped out of every paint and only appeared after a window
    // resize invalidated the whole client area. Invalidate the real
    // strip here so every redraw reaches the screen.
    if (g_Block && g_Block->MainWindow()) {
        const RECT area{6, TimelineOriginY(), width - 4, TimelineOriginY() + 50};
        InvalidateRect(g_Block->MainWindow(), &area, FALSE);
    }
}

} // namespace mikudancestudio
