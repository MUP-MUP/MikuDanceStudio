#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

#include "mikudancestudio/panel_controls.hpp"

namespace mikudancestudio {
class MMDApp;

namespace editor {
enum class HistorySource {
    Button,
    Shortcut
};
void ApplyHistory(MMDApp& app, HWND window, int command, HistorySource source);

// Global-track (camera/light/self-shadow/gravity/accessory) undo history,
// used in camera mode where the per-model history does not apply.
// PushGlobalKeyUndo snapshots every global track before an edit;
// ClearGlobalKeyUndo drops the history (project load / new project).
void PushGlobalKeyUndo(MMDApp& app);
void ClearGlobalKeyUndo();
bool ApplyGlobalHistory(MMDApp& app, bool redo);
bool GlobalUndoAvailable();
bool GlobalRedoAvailable();

inline void EnableUndo(HWND window) {
    EnableWindow(GetDlgItem(window, panel::kUndoButton), TRUE);
    EnableWindow(GetDlgItem(window, panel::kRedoButton), FALSE);
}
} // namespace editor
} // namespace mikudancestudio
