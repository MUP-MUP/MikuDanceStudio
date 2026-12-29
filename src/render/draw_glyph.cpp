#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cstring>

#include "mikudancestudio/font_names.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {

int DrawGlyph(MMDApp* app, const char* text, HDC hdc, int size, int x, int y, unsigned char r,
              unsigned char g, unsigned char b, unsigned char bold) {
    LOGFONTA description{};
    description.lfHeight = -size;
    description.lfCharSet = SHIFTJIS_CHARSET;
    if (bold == 0)
        description.lfWeight = FW_NORMAL;
    else if (bold == 1)
        description.lfWeight = FW_BOLD;
    strcpy_s(description.lfFaceName, app->EnglishUI() ? "Arial" : kUiFontName);

    // Cache fonts: creating/destroying one per label made timeline
    // repaint (ruler + panel labels) a drag-select bottleneck.
    struct CachedFont { int size; int weight; bool english; HFONT font; };
    static CachedFont cache[16]{};
    static int cacheCount = 0;
    const bool english = app->EnglishUI() != 0;
    HFONT font = nullptr;
    for (int i = 0; i < cacheCount; ++i)
        if (cache[i].size == size && cache[i].weight == description.lfWeight &&
            cache[i].english == english)
            font = cache[i].font;
    if (!font) {
        font = CreateFontIndirectA(&description);
        if (cacheCount < 16)
            cache[cacheCount++] = {size, description.lfWeight, english, font};
    }
    HGDIOBJ oldFont = SelectObject(hdc, font);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(r, g, b));

    const int length = static_cast<int>(std::strlen(text));
    TextOutA(hdc, x, y, text, length);
    SIZE extent{};
    GetTextExtentPoint32A(hdc, text, length, &extent);

    SelectObject(hdc, oldFont);
    return extent.cx;
}

} // namespace mikudancestudio
