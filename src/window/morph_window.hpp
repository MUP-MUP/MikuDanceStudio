#pragma once

namespace mikudancestudio {
class MMDApp;

// Modeless 表情モーフ window (search + panel-group filter + per-morph
// slider / value / register / previous-next key). State lives in
// morph_window.cpp; opening again while it exists just raises it.
void OpenMorphWindow(MMDApp* app);
} // namespace mikudancestudio
