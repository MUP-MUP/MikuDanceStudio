#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikudancestudio/panel_controls.hpp"
#include "panel_layout.hpp"
#include <Windows.h>

#include <algorithm>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {

void LayoutViewportPanels(MMDApp* app) {
    const HWND window = app->ViewportWindow();
    RECT client{};
    GetClientRect(window, &client);
    const auto& viewport = app->ViewportRect();
    const auto move = [&](int id, int x, int y, int width, int height) {
        MoveWindow(GetDlgItem(window, id), x, y, width, height, TRUE);
    };
    const auto hide = [&](int id) { ShowWindow(GetDlgItem(window, id), SW_HIDE); };

    // 情報 / 美影 / 省エネ / 座標軸 buttons removed. Functions stay
    // reachable via 表示 menu (フレームレート表示 / 座標軸表示) and
    // 旧メニュー (美影 / 省エネ). State checkboxes remain but hidden.
    hide(panel::kInfoCheckbox);
    hide(panel::kSelfShadowCheckbox);
    hide(panel::kFrameVolumeCheckbox);
    hide(panel::kCoordAxisCheckbox);

    if (app->FloatingWindow() != nullptr) {
        // Separate window keeps the readout row under the viewport.
        const int y = viewport.bottom;
        move(panel::kModelEditToggle, 5, y + 3, 55, 27);
        move(panel::kResetPositionXButton, 140, y + 9, 16, 17);
        move(panel::kReadoutPosXEdit, 157, y + 11, 53, 14);
        move(panel::kResetPositionYButton, 213, y + 9, 16, 17);
        move(panel::kReadoutPosYEdit, 230, y + 11, 53, 14);
        move(panel::kResetPositionZButton, 286, y + 9, 16, 17);
        move(panel::kReadoutPosZEdit, 303, y + 11, 53, 14);
        move(panel::kResetRotationXButton, 400, y + 9, 16, 17);
        move(panel::kReadoutRotXEdit, 417, y + 11, 38, 14);
        move(panel::kResetRotationYButton, 458, y + 9, 16, 17);
        move(panel::kReadoutRotYEdit, 475, y + 11, 38, 14);
        move(panel::kResetRotationZButton, 516, y + 9, 16, 17);
        move(panel::kReadoutRotZEdit, 533, y + 11, 38, 14);
        move(panel::kCameraDistanceButton, 579, y + 8, 36, 21);
        move(panel::kReadoutDistEdit, 616, y + 11, 53, 14);
        move(panel::kSetGoToFrameButton, client.right - 361, y + 5, 40, 20);
        move(panel::kGotoFrameEdit, client.right - 318, y + 8, 35, 14);
        move(panel::kGoToFrameButton, client.right - 280, y + 5, 40, 20);
        RefreshVisibleControls(window, panel::kModelEditToggle, panel::kCoordAxisCheckbox);
        hide(panel::kInfoCheckbox);
        hide(panel::kSelfShadowCheckbox);
        hide(panel::kFrameVolumeCheckbox);
        hide(panel::kCoordAxisCheckbox);
        return;
    }

    // Main window: readout bar deleted. カメラ中心 row and 角度/距離 row
    // sit in the empty bottom-left area (two rows aligned with the
    // フレーム操作 / undo rows); セット/Go sits left of フレーム操作.
    const int bottom = client.bottom;
    const int row1 = bottom - 224;
    const int row2 = bottom - 196;
    move(panel::kModelEditToggle, 5, row1, 55, 27);
    move(panel::kResetPositionXButton, 140, row1 + 2, 16, 17);
    move(panel::kReadoutPosXEdit, 157, row1 + 4, 53, 14);
    move(panel::kResetPositionYButton, 213, row1 + 2, 16, 17);
    move(panel::kReadoutPosYEdit, 230, row1 + 4, 53, 14);
    move(panel::kResetPositionZButton, 286, row1 + 2, 16, 17);
    move(panel::kReadoutPosZEdit, 303, row1 + 4, 53, 14);

    move(panel::kResetRotationXButton, 140, row2 + 2, 16, 17);
    move(panel::kReadoutRotXEdit, 157, row2 + 4, 38, 14);
    move(panel::kResetRotationYButton, 198, row2 + 2, 16, 17);
    move(panel::kReadoutRotYEdit, 215, row2 + 4, 38, 14);
    move(panel::kResetRotationZButton, 256, row2 + 2, 16, 17);
    move(panel::kReadoutRotZEdit, 273, row2 + 4, 38, 14);
    move(panel::kCameraDistanceButton, 320, row2 + 1, 36, 21);
    move(panel::kReadoutDistEdit, 359, row2 + 4, 53, 14);

    const int frameX = client.right / 2 - 119; // フレーム操作 group left
    const int setX = std::max(430, frameX - 170);
    move(panel::kSetGoToFrameButton, setX, row1, 40, 20);
    move(panel::kGotoFrameEdit, setX + 43, row1 + 3, 35, 14);
    move(panel::kGoToFrameButton, setX + 81, row1, 40, 20);

    RefreshVisibleControls(window, panel::kModelEditToggle, panel::kCoordAxisCheckbox);
    hide(panel::kInfoCheckbox);
    hide(panel::kSelfShadowCheckbox);
    hide(panel::kFrameVolumeCheckbox);
    hide(panel::kCoordAxisCheckbox);
}

} // namespace mikudancestudio
