#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikudancestudio/panel_controls.hpp"
#include "panel_layout.hpp"
#include <Windows.h>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {

void LayoutViewportPanels(MMDApp* app) {
    const HWND window = app->ViewportWindow();
    RECT client{};
    GetClientRect(window, &client);
    const int left = 0;
    const auto& viewport = app->ViewportRect();
    const auto move = [&](int id, int x, int y, int width, int height) {
        const HWND control = GetDlgItem(window, id);
        if (x < left || x > client.right)
            MoveWindow(control, -9000, -9000, 1, 1, TRUE);
        else
            MoveWindow(control, x, y, width, height, TRUE);
    };
    const auto moveLeft = [&](int id, int x, int y, int width, int height) {
        move(id, left + x, viewport.bottom + y, width, height);
    };
    const auto moveRight = [&](int id, int x, int y, int width, int height) {
        move(id, client.right - x, viewport.top + y, width, height);
    };

    moveLeft(panel::kModelEditToggle, 5, 3, 55, 27);
    moveLeft(panel::kResetPositionXButton, 140, 9, 16, 17);
    moveLeft(panel::kReadoutPosXEdit, 157, 11, 53, 14);
    moveLeft(panel::kResetPositionYButton, 213, 9, 16, 17);
    moveLeft(panel::kReadoutPosYEdit, 230, 11, 53, 14);
    moveLeft(panel::kResetPositionZButton, 286, 9, 16, 17);
    moveLeft(panel::kReadoutPosZEdit, 303, 11, 53, 14);
    moveLeft(panel::kResetRotationXButton, 400, 9, 16, 17);
    moveLeft(panel::kReadoutRotXEdit, 417, 11, 38, 14);
    moveLeft(panel::kResetRotationYButton, 458, 9, 16, 17);
    moveLeft(panel::kReadoutRotYEdit, 475, 11, 38, 14);
    moveLeft(panel::kResetRotationZButton, 516, 9, 16, 17);
    moveLeft(panel::kReadoutRotZEdit, 533, 11, 38, 14);
    moveLeft(panel::kCameraDistanceButton, 579, 8, 36, 21);
    moveLeft(panel::kReadoutDistEdit, 616, 11, 53, 14);

    // Former top-header group: now right-aligned in the readout bar,
    // to the right of the distance field.
    const int readoutY = viewport.bottom + 5;
    const auto moveReadoutRight = [&](int id, int xFromRight, int width, int height) {
        move(id, client.right - xFromRight, readoutY, width, height);
    };
    moveReadoutRight(panel::kCoordAxisCheckbox, 60, 50, 20);
    moveReadoutRight(panel::kFrameVolumeCheckbox, 115, 50, 20);
    moveReadoutRight(panel::kInfoCheckbox, 170, 50, 20);
    moveReadoutRight(panel::kSelfShadowCheckbox, 225, 50, 20);
    moveReadoutRight(panel::kGoToFrameButton, 280, 40, 20);
    move(panel::kGotoFrameEdit, client.right - 318, readoutY + 3, 35, 14);
    moveReadoutRight(panel::kSetGoToFrameButton, 361, 40, 20);

    RefreshVisibleControls(window, panel::kModelEditToggle, panel::kCoordAxisCheckbox);
}

} // namespace mikudancestudio
