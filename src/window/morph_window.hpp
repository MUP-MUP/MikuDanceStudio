#pragma once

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
} // namespace mikudancestudio
