#pragma once

namespace mikudancestudio {

class MMDApp;

// Shortcut customisation (オプション > ショートカット設定).
//
// Bindings are keyed by command ID: menu commands
// (include/mikudancestudio/menu_commands.h) and panel/custom buttons
// share the WM_COMMAND space, so both can be assigned.  Only
// deviations from the built-in defaults are persisted, one per line
// in Data\shortcuts.txt ("<commandId> <virtualKey> <modifiers>",
// modifiers bitmask 1=Ctrl 2=Shift 4=Alt, virtualKey 0 = cleared).
//
// A command whose binding was changed or cleared no longer reacts to
// its hard-coded default key: the keyboard ladder asks
// ShortcutDefaultSuppressed() before running a default action, and
// DispatchCustomShortcuts() fires the replacement binding instead.
// Commands left at their default keep the original context guards
// (camera mode, playback, ...); a user-assigned key dispatches
// WM_COMMAND unconditionally except while typing in an edit control
// (the caller passes that as `allowsShortcuts`).

void ShowShortcutSettingsDialog(MMDApp* app);

// Poll user-assigned keys (edge-triggered) and dispatch WM_COMMAND
// to the main window.  Called from ConsumeKeyboardInput.
void DispatchCustomShortcuts(MMDApp* app, bool allowsShortcuts);

// True when the user changed or cleared this command's binding, so
// its hard-coded default key must not run the command any more.
bool ShortcutDefaultSuppressed(MMDApp* app, int commandId);

} // namespace mikudancestudio
