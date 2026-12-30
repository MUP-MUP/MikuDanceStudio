#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace mikudancestudio {
class MMDApp;

// Modeless 表情モーフ window (search + panel-group filter + per-morph
// slider / value / register / previous-next key). State lives in
// morph_window.cpp; opening again while it exists just raises it.
// Docked mode (default) embeds it as a child in the right letterbox
// black bar; floating mode is the original separate window. The choice
// persists in Data\morph_window.txt.
void OpenMorphWindow(MMDApp* app);
bool MorphWindowDocked(MMDApp& app);
void SetMorphWindowDocked(MMDApp* app, bool docked);
// When the morph window is currently docked as a visible child of the
// main window, returns its rectangle in main-client coordinates. The
// D3D Present path and the main WM_PAINT black-bar fill must exclude
// this rectangle: Present blits straight to the window (it does not
// honour WS_CLIPCHILDREN), and the parent paint DC is only clipped to
// children when the main window has WS_CLIPCHILDREN, so either one
// painting the full client width erases the docked panel.
bool MorphDockedRect(RECT& rect);
} // namespace mikudancestudio
