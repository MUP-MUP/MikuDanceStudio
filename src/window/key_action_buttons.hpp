#pragma once

namespace mikudancestudio {
class MMDApp;

// Central-right key-action buttons (全キー選択 / 対象全キー / 物理解除 /
// 対象へペースト / 外部親1 / 外部親2). The recorded external-parent target
// lives in key_action_buttons.cpp so no other translation unit (in
// particular the tests that compile sources directly) gains a dependency
// on custom_menus.cpp. Returns true when the id was one of these buttons.
bool HandleKeyActionButton(MMDApp* app, int id);
} // namespace mikudancestudio
