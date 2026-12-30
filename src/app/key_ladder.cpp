#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikudancestudio/menu_commands.h"
#include <Windows.h>

#include <cstdint>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "../window/edit_history.hpp"
#include "../window/menu_state.hpp"
#include "../window/panel_input.hpp"
#include "../window/window_commands.hpp"
#include "../window/shortcut_dialog.hpp"
#include "pump_input.hpp"

namespace mikudancestudio {

namespace {

void HandleBoneToolKey(MMDApp& app, ViewportEditMode mode) {
    const HWND window = app.MainWindow();
    const bool rotate = mode == ViewportEditMode::Rotate;
    if (app.CtrlModifierActive()) {
        const int button = rotate ? panel::kRedoButton : panel::kUndoButton;
        if (!ShortcutDefaultSuppressed(&app, button))
            editor::ApplyHistory(app, window, button, editor::HistorySource::Shortcut);
        return;
    }
    CheckDlgButton(window, panel::kBoneSelectRadio, BST_UNCHECKED);
    CheckDlgButton(window, panel::kBoxSelectRadio, BST_UNCHECKED);
    CheckDlgButton(window, rotate ? panel::kBoneMoveRadio : panel::kBoneRotateRadio, BST_UNCHECKED);
    CheckDlgButton(window, rotate ? panel::kBoneRotateRadio : panel::kBoneMoveRadio, BST_CHECKED);
    app.EditMode() = mode;
}

} // namespace

void ConsumeKeyboardInput(MMDApp* app, const KeyboardInputContext& input) {
    auto& state = app->state;
    const HWND main = app->MainWindow();
    const auto pressed = [&](LetterKey letter) {
        return app->LetterKeyState(letter) == key::Pressed;
    };
    const auto command = [&](int id) { SendMessageA(main, WM_COMMAND, id, 0); };
    // Commands run synchronously. Keep the original focus snapshot, but read
    // playback and viewport state again after commands that can change them.
    const auto enabled = [&] { return input.AllowsShortcuts(*app); };
    // User-assigned keys (Data\shortcuts.txt); commands whose binding
    // changed are suppressed below so the old default stays inert.
    DispatchCustomShortcuts(app, enabled());
    const auto defaultActive = [&](int id) { return !ShortcutDefaultSuppressed(app, id); };

    if (pressed(LetterKey::B) && enabled() && defaultActive(MDS_CMD_TOGGLE_BLACK_BACKGROUND))
        menu::ToggleFlag(main, MDS_CMD_TOGGLE_BLACK_BACKGROUND, state.blackBackgroundEnabled);
    if (pressed(LetterKey::V) && enabled()) {
        if (app->CtrlModifierActive() && !app->PlaybackActive()) {
            if (defaultActive(panel::kPasteButton))
                command(panel::kPasteButton);
        } else if (app->ShiftModifierActive()) {
            if (defaultActive(MDS_CMD_TOGGLE_MODEL_NON_DISPLAY))
                menu::ToggleFlag(main, MDS_CMD_TOGGLE_MODEL_NON_DISPLAY,
                                 state.modelNonDisplayMode);
        } else if (defaultActive(MDS_CMD_TOGGLE_MODEL_TRANSPARENCY)) {
            ToggleModelTransparency(*app);
        }
    }
    if (pressed(LetterKey::C) && enabled() && !app->PlaybackActive()) {
        if (app->CtrlModifierActive()) {
            if (defaultActive(panel::kCopyFramesButton))
                command(panel::kCopyFramesButton);
        }
        else if (!app->CameraMode()) {
            panel::ClearOtherBoneTools(main, panel::kBoneSelectRadio);
            const bool enable = IsDlgButtonChecked(main, panel::kBoneSelectRadio) != BST_CHECKED;
            app->EditMode() = enable ? ViewportEditMode::Bone : ViewportEditMode::None;
            CheckDlgButton(main, panel::kBoneSelectRadio, enable ? BST_CHECKED : BST_UNCHECKED);
        }
    }
    PumpInterpolationToggle(app, input);
    PumpDeleteRebuild(app, input);

    if (input.AllowsMainWindowCommands(*app)) {
        if (pressed(LetterKey::H) && !app->CameraMode() && !app->PlaybackActive() &&
            defaultActive(MDS_CMD_REGISTER_ALL_MORPH_FRAMES))
            command(MDS_CMD_REGISTER_ALL_MORPH_FRAMES);
        if (pressed(LetterKey::I) && !app->PlaybackActive() &&
            defaultActive(MDS_CMD_INSERT_BONE_CAMERA_FRAME_LINE))
            InsertBoneCameraFrameLine(app);
        if (pressed(LetterKey::K) && !app->PlaybackActive() &&
            defaultActive(MDS_CMD_DELETE_BONE_CAMERA_FRAME_LINE))
            DeleteBoneCameraFrameLine(app);
        if (pressed(LetterKey::U) && !app->PlaybackActive() &&
            defaultActive(MDS_CMD_INSERT_MORPH_LIGHT_FRAME_LINE))
            InsertFacialLightFrameLine(app);
        if (pressed(LetterKey::J) && !app->PlaybackActive() &&
            defaultActive(MDS_CMD_DELETE_MORPH_LIGHT_FRAME_LINE))
            DeleteFacialLightFrameLine(app);
    }
    PumpTabCycle(app, input);
    PumpFullscreenKeys(app, input);

    if (pressed(LetterKey::G) && enabled()) {
        if (app->ShiftModifierActive())
            app->SelfShadowCompositionEnabled() = !app->SelfShadowCompositionEnabled();
        else if (app->CtrlModifierActive())
            FineShadowModeNotice(app);
        else
            GoToEnteredFrame(*app, app->ViewportWindow());
    }
    if (pressed(LetterKey::L) && enabled())
        app->CycleViewportCoordinates();
    ConsumeArrowKeyNavigation(app, input);

    // Save also works while an edit control has focus.
    // Ctrl+Shift+S = Save As, Ctrl+Alt+Shift+S = Increment and Save.
    if (pressed(LetterKey::S) && app->CtrlModifierActive() && input.HasFocus(*app)) {
        if (app->ShiftModifierActive() && app->AltModifierActive()) {
            if (defaultActive(MDS_CMD_INCREMENT_AND_SAVE))
                command(MDS_CMD_INCREMENT_AND_SAVE);
        } else if (app->ShiftModifierActive()) {
            if (defaultActive(MDS_CMD_SAVE_PROJECT_AS))
                command(MDS_CMD_SAVE_PROJECT_AS);
        } else if (!app->AltModifierActive() && defaultActive(MDS_CMD_SAVE_PROJECT)) {
            command(MDS_CMD_SAVE_PROJECT);
            MessageBeep(MB_ICONINFORMATION);
        }
    }
    // Edge-triggered non-letter defaults (Space/Home/End/yen).
    {
        static bool wasDown[256] = {};
        const auto edge = [&](int vk) {
            const bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
            const bool fired = down && !wasDown[vk];
            wasDown[vk] = down;
            return fired;
        };
        const bool space = edge(VK_SPACE);
        const bool home = edge(VK_HOME);
        const bool end = edge(VK_END);
        const bool yen = edge(VK_OEM_5) | edge(VK_OEM_102);
        if (enabled() && !app->CtrlModifierActive() && !app->AltModifierActive()) {
            if (space && !app->FrameStepPlayback() && defaultActive(panel::kPlayButton)) {
                CheckDlgButton(main, panel::kPlayButton,
                               app->PlaybackActive() ? BST_UNCHECKED : BST_CHECKED);
                command(panel::kPlayButton);
                SetFocus(main);
            }
            if (home && !app->PlaybackActive() && defaultActive(panel::kFirstFrameButton))
                command(panel::kFirstFrameButton);
            if (end && !app->PlaybackActive() && defaultActive(panel::kLastFrameButton))
                command(panel::kLastFrameButton);
            if (yen && !app->PlaybackActive() &&
                defaultActive(MDS_CMD_RESET_POSITION_ROTATION))
                command(MDS_CMD_RESET_POSITION_ROTATION);
        }
    }
    if (pressed(LetterKey::P) && enabled() && !app->FrameStepPlayback() &&
        defaultActive(panel::kPlayButton)) {
        CheckDlgButton(main, panel::kPlayButton,
                       app->PlaybackActive() ? BST_UNCHECKED : BST_CHECKED);
        command(panel::kPlayButton);
        SetFocus(main);
    }
    if (pressed(LetterKey::F) && enabled() && !app->FrameStepPlayback() &&
        defaultActive(MDS_CMD_PASTE_AT_DIFFERENT_FRAME))
        command(MDS_CMD_PASTE_AT_DIFFERENT_FRAME);

    PumpGlobalEnterRegister(app, input);
    if (enabled() && !app->CameraMode() && !app->PlaybackActive()) {
        if (pressed(LetterKey::X))
            HandleBoneToolKey(*app, ViewportEditMode::Rotate);
        if (pressed(LetterKey::Z))
            HandleBoneToolKey(*app, ViewportEditMode::Move);
        if (state.enterKeyState == key::Pressed && state.menuKeyState != key::Held &&
            defaultActive(panel::kRegisterFrameButton))
            command(panel::kRegisterFrameButton);
        if (pressed(LetterKey::A) && defaultActive(panel::kSelectAllBonesButton))
            command(panel::kSelectAllBonesButton);
        if (pressed(LetterKey::S) && !app->CtrlModifierActive() &&
            defaultActive(panel::kSelectUnregisteredBonesButton))
            command(panel::kSelectUnregisteredBonesButton);
        if (pressed(LetterKey::D) && defaultActive(MDS_CMD_CENTER_POSITION_BIAS))
            command(MDS_CMD_CENTER_POSITION_BIAS);
    }
    PumpEscStop(app, input);
    ConsumeNumpadViewPresets(app, input);
    if (pressed(LetterKey::R) && enabled() && !app->CameraMode() && !app->FrameStepPlayback() &&
        defaultActive(MDS_CMD_MULTIPLY_BONE_FRAMES))
        command(MDS_CMD_MULTIPLY_BONE_FRAMES);
}

void ConsumeKeyboardInput(MMDApp* app) {
    const HWND focus = GetFocus();
    ConsumeKeyboardInput(app, {focus, !PumpPanelFocusChain(app, focus)});
}

} // namespace mikudancestudio
