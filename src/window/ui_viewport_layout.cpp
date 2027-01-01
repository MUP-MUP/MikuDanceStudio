#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikudancestudio/panel_controls.hpp"
#include "panel_layout.hpp"
#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <string>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {


void SyncViewportMirrorControls(MMDApp* app) {
    const HWND window = app->MainWindow();
    if (!window)
        return;
    if (HWND button = GetDlgItem(window, panel::kViewportSelectButton)) {
        // Hidden while playing; restored when playback stops.
        ShowWindow(button, app->PlaybackActive() ? SW_HIDE : SW_SHOW);
        SendMessageW(button, BM_SETCHECK,
                     app->EditMode() == ViewportEditMode::Bone ? BST_CHECKED
                                                               : BST_UNCHECKED,
                     0);
    }
    HWND source = GetDlgItem(window, panel::kMainComboModel);
    HWND mirror = GetDlgItem(window, panel::kViewportModelCombo);
    if (!source || !mirror)
        return;
    const int count = static_cast<int>(SendMessageA(source, CB_GETCOUNT, 0, 0));
    const int mirrorCount = static_cast<int>(SendMessageA(mirror, CB_GETCOUNT, 0, 0));
    bool same = count == mirrorCount;
    if (same) {
        for (int i = 0; i < count; ++i) {
            char a[256] = {}, b[256] = {};
            SendMessageA(source, CB_GETLBTEXT, i, reinterpret_cast<LPARAM>(a));
            SendMessageA(mirror, CB_GETLBTEXT, i, reinterpret_cast<LPARAM>(b));
            if (std::strcmp(a, b) != 0) {
                same = false;
                break;
            }
        }
    }
    const bool dropped = SendMessageA(mirror, CB_GETDROPPEDSTATE, 0, 0) != 0;
    if (!same && !dropped) {
        SendMessageA(mirror, CB_RESETCONTENT, 0, 0);
        for (int i = 0; i < count; ++i) {
            char text[256] = {};
            SendMessageA(source, CB_GETLBTEXT, i, reinterpret_cast<LPARAM>(text));
            SendMessageA(mirror, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
        }
    }
    const int selection = static_cast<int>(SendMessageA(source, CB_GETCURSEL, 0, 0));
    if (!dropped &&
        selection != static_cast<int>(SendMessageA(mirror, CB_GETCURSEL, 0, 0)))
        SendMessageA(mirror, CB_SETCURSEL, selection, 0);
}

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
        hide(panel::kViewportSelectButton);
        hide(panel::kViewportModelCombo);
        return;
    }

    // Main window: readout bar deleted. カメラ中心 row and 角度/距離 row
    // sit in the empty bottom-left area (two rows aligned with the
    // フレーム操作 / undo rows); セット/Go sits left of フレーム操作.
    const int bottom = client.bottom;
    const int row1 = bottom - 224;
    const int row2 = bottom - 196;
    move(panel::kModelEditToggle, 5, row1, 55, 27);
    // One shared grid for both rows so the X/Y/Z columns line up:
    // [axis button 16][gap 1][edit 46], column pitch 65. The row labels
    // (カメラ中心 / 角度, painted in PaintViewportStatus) sit at x=64,
    // vertically centred on the same rows. 距離 gets a wider button
    // (42, same 17 height as the axis buttons) and the same edit width;
    // the group ends at x=428, clear of the セット group at x>=430.
    constexpr int kColumnX = 138;
    constexpr int kColumnPitch = 65;
    constexpr int kAxisButtonWidth = 16;
    constexpr int kButtonHeight = 17;
    constexpr int kEditWidth = 46;
    constexpr int kEditHeight = 14;
    static_assert(panel::kResetPositionZButton == panel::kResetPositionXButton + 2 &&
                  panel::kResetRotationZButton == panel::kResetRotationXButton + 2 &&
                  panel::kReadoutPosZEdit == panel::kReadoutPosXEdit + 2 &&
                  panel::kReadoutRotZEdit == panel::kReadoutRotXEdit + 2);
    for (int axis = 0; axis < 3; ++axis) {
        const int columnX = kColumnX + axis * kColumnPitch;
        const int editX = columnX + kAxisButtonWidth + 1;
        move(panel::kResetPositionXButton + axis, columnX, row1 + 2, kAxisButtonWidth,
             kButtonHeight);
        move(panel::kReadoutPosXEdit + axis, editX, row1 + 4, kEditWidth, kEditHeight);
        move(panel::kResetRotationXButton + axis, columnX, row2 + 2, kAxisButtonWidth,
             kButtonHeight);
        move(panel::kReadoutRotXEdit + axis, editX, row2 + 4, kEditWidth, kEditHeight);
    }
    constexpr int kDistanceButtonX = kColumnX + 2 * kColumnPitch + kAxisButtonWidth + 1 +
                                     kEditWidth + 6; // 337
    constexpr int kDistanceButtonWidth = 42;
    move(panel::kCameraDistanceButton, kDistanceButtonX, row2 + 2, kDistanceButtonWidth,
         kButtonHeight);
    move(panel::kReadoutDistEdit, kDistanceButtonX + kDistanceButtonWidth + 3, row2 + 4,
         kEditWidth, kEditHeight);

    const int frameX = client.right / 2 - 119; // フレーム操作 group left
    const int setX = std::max(430, frameX - 170);
    move(panel::kSetGoToFrameButton, setX, row1, 40, 20);
    move(panel::kGotoFrameEdit, setX + 43, row1 + 3, 35, 14);
    move(panel::kGoToFrameButton, setX + 81, row1, 40, 20);

    // Viewport mirrors: モデル操作 combo top-right; 選択 button above
    // the local/global label (drawn at right-130..right-10,
    // bottom-115..bottom-85 in viewScale units).
    {
        const auto& view = app->ViewportRect();
        const float scale =
            app->Renderer() && app->Renderer()->viewScale > 0.0f
                ? app->Renderer()->viewScale
                : 1.0f;
        move(panel::kViewportModelCombo, view.right - 208, view.top + 8, 200, 300);
        move(panel::kViewportSelectButton,
             view.right - static_cast<int>(130 * scale),
             view.bottom - static_cast<int>(150 * scale), 70, 26);
        for (int id : {panel::kViewportModelCombo, panel::kViewportSelectButton}) {
            HWND control = GetDlgItem(window, id);
            if (!control)
                continue;
            EnableWindow(control, TRUE);
            const bool hideForPlayback =
                id == panel::kViewportSelectButton && app->PlaybackActive();
            SetWindowPos(control, HWND_TOP, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE |
                             (hideForPlayback ? SWP_HIDEWINDOW : SWP_SHOWWINDOW));
        }
        SyncViewportMirrorControls(app);
    }

    RefreshVisibleControls(window, panel::kModelEditToggle, panel::kCoordAxisCheckbox);
    hide(panel::kInfoCheckbox);
    hide(panel::kSelfShadowCheckbox);
    hide(panel::kFrameVolumeCheckbox);
    hide(panel::kCoordAxisCheckbox);
}

} // namespace mikudancestudio
