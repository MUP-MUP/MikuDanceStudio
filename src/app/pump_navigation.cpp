#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commctrl.h> // TBM_SETPOS

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "mikudancestudio/d3dx_api.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/view_preset_angles.hpp"
#include "mikudancestudio/view_preset_fov.hpp"

#include "pump_input.hpp"
#include "../render/camera.hpp"
#include "../window/window_commands.hpp"
#include "../window/shortcut_dialog.hpp"
#include "mikudancestudio/panel_controls.hpp"

namespace mikudancestudio {

void SelectPrevEditTarget(MMDApp* app);
void SelectNextEditTarget(MMDApp* app);

namespace {

bool CameraFollowsParent(const MMDApp& app) {
    return app.state.cameraParentModel >= 0 && (app.state.followCameraEnabled & 1) != 0;
}

void PanFreeCamera(MMDApp* app, int dx, int dy, ViewportDragScalar scale) {
    d3dx::D3DXMATRIXF pitch{}, yaw{}, roll{}, rotation{};
    d3dx::Api::rotY(&yaw, app->CameraYaw());
    d3dx::Api::rotX(&pitch, app->CameraPitch());
    d3dx::Api::multiply(&rotation, &pitch, &yaw);
    d3dx::Api::rotZ(&roll, -app->CameraRoll());
    d3dx::Api::multiply(&rotation, &roll, &rotation);

    const ViewportDragScalar horizontal = -dx;
    const ViewportDragScalar vertical = dy;
    const auto displacement = [&](int axis) {
        return horizontal * rotation.m[0][axis] * scale +
               vertical * rotation.m[1][axis] * scale + rotation.m[3][axis];
    };
    app->CameraPositionX() = static_cast<float>(app->CameraPositionX() + displacement(0));
    app->CameraPositionY() = static_cast<float>(app->CameraPositionY() + displacement(1));
    app->CameraPositionZ() = static_cast<float>(app->CameraPositionZ() - displacement(2));
}

void PanParentedCamera(MMDApp* app, int dx, int dy) {
    const ViewportDragScalar pixelScale = app->ShiftModifierActive() ? 2e-4f
                                        : app->CtrlModifierActive() ? 2e-6f : 2e-5f;
    const float depth = std::fabs(app->CameraPositionZ());
    const float depthFactor = depth <= 0.3f ? 10.0f : std::max(depth, 1.0f);
    const float fov = app->CameraFov();
    app->CameraPositionX() = static_cast<float>(app->CameraPositionX() - dx * pixelScale * depthFactor * fov);
    app->CameraPositionY() = static_cast<float>(app->CameraPositionY() + dy * pixelScale * depthFactor * fov);
}

} // namespace

ViewportDragScalar PositionDragStep(const MMDApp& app) {
    if (app.ShiftModifierActive())
        return 0.5f;
    return app.CtrlModifierActive() ? 0.005f : 0.05f;
}

void PanViewport(MMDApp* app, PanSource source) {
    const int dx = app->MouseX() - app->PreviousMouseX();
    const int dy = app->MouseY() - app->PreviousMouseY();
    if (!app->CameraMode()) {
        const auto scale = PositionDragStep(*app);
        app->ViewOffsetY() = static_cast<float>(app->ViewOffsetY() + dy * scale);
        app->ViewOffsetX() = static_cast<float>(app->ViewOffsetX() - dx * scale);
        if (source == PanSource::MiddleButton && IsEditingCameraFollowTarget(*app))
            SetCameraFollowHintHighlighted(app, true);
    } else if (app->CameraParentModel() >= 0) {
        PanParentedCamera(app, dx, dy);
    } else {
        const auto step = PositionDragStep(*app);
        PanFreeCamera(app, dx, dy, source == PanSource::Toolbar ? 2 * step : step);
    }
    PostViewRefresh(app);
}

bool ViewportInputEnabled(const MMDApp& app) {
    return (app.state.viewportInputActive & 1) != 0;
}

bool KeyboardInputContext::AllowsMainWindowCommands(const MMDApp& app) const {
    return focus == app.state.hwnd && focusNotInPanelEdit;
}

bool KeyboardInputContext::HasFocus(const MMDApp& app) const {
    return focus == app.state.hwnd || ViewportInputEnabled(app);
}

bool KeyboardInputContext::AllowsShortcuts(const MMDApp& app) const {
    return focusNotInPanelEdit && HasFocus(app);
}

bool IsEditingCameraFollowTarget(const MMDApp& app) {
    return app.CameraMode() == 0 && app.PlaybackActive() == 0 && CameraFollowsParent(app) &&
           app.state.cameraParentModel == app.SelectedModelSlot();
}

void SetCameraFollowHintHighlighted(MMDApp* app, bool highlighted) {
    app->state.viewDirty = highlighted;
    app->WindowLayoutReady() = 0;
    InvalidateSelectionReadouts(app);
    app->WindowLayoutReady() = 1;
}

void ConsumeArrowKeyNavigation(MMDApp* app, const KeyboardInputContext& input) {
    if (!input.AllowsShortcuts(*app) || app->PlaybackActive())
        return;
    auto& state = app->state;
    // All directions share the initial delay. After it expires the action
    // repeats on every frame until a new direction is pressed.
    const auto repeatDue = [&](int button) {
        if (button != key::Held)
            return false;
        state.keyRepeatTimer += state.deltaTime;
        return state.keyRepeatTimer > 0.4f;
    };
    const auto step = [&](int button, bool forward) {
        if (app->CtrlModifierActive()) {
            if (button == key::Pressed) {
                if (forward)
                    JumpNextKeyframe(app);
                else
                    JumpPrevKeyframe(app);
            }
        } else if (ShortcutDefaultSuppressed(
                       app, forward ? panel::kNextFrameButton : panel::kPreviousFrameButton)) {
            // Left/Right reassigned in shortcut settings.
        } else if (button == key::Pressed) {
            StepFrame(app, forward);
            state.keyRepeatTimer = 0;
        } else if (repeatDue(button)) {
            if (forward)
                app->WindowLayoutReady() = 0;
            StepFrame(app, forward);
        }
    };
    step(state.rightKeyState, true);
    if (state.rightKeyState == key::Released)
        app->WindowLayoutReady() = 1;
    step(state.leftKeyState, false);

    const auto cycle = [&](int button, auto camera, auto bone) {
        if (button != key::Pressed && !repeatDue(button))
            return;
        if (app->CameraMode())
            camera(app);
        else
            bone(app);
        if (button == key::Pressed)
            state.keyRepeatTimer = 0;
    };
    cycle(state.upKeyState, SelectPrevEditTarget, SelectPreviousDisplayBone);
    cycle(state.downKeyState, SelectNextEditTarget, SelectNextDisplayBone);
}

static void DragCamera(MMDApp* app) {
    const int dx = app->MouseX() - app->PreviousMouseX();
    const int dy = app->MouseY() - app->PreviousMouseY();
    constexpr ViewportDragScalar pan = 0.1f;
    constexpr ViewportDragScalar orbit = 0.01f;
    if (!app->CameraMode() && app->ShiftModifierActive()) {
        app->ViewOffsetY() = static_cast<float>(app->ViewOffsetY() + dy * pan);
        app->ViewOffsetX() = static_cast<float>(app->ViewOffsetX() - dx * pan);
    } else if (app->CtrlModifierActive()) {
        app->CameraDistance() = static_cast<float>(app->CameraDistance() - dy * pan);
    } else {
        app->CameraYaw() = static_cast<float>(app->CameraYaw() - dx * orbit);
        app->CameraPitch() = static_cast<float>(app->CameraPitch() - dy * orbit);
    }
    if (app->CameraMode() && app->state.coordinateSystem != ViewportCoordinates::Accessory)
        SelectTimelineTrack(GlobalTimelineTrack::Camera);
    PostViewRefresh(app);
}

// ---------------------------------------------------------------------------
// Blender Industry Compatible viewport navigation.
//
// Alt+LMB orbits around the polygon point under the cursor at drag start,
// Alt+MMB pans, Alt+RMB zooms toward that point, and the wheel zooms toward
// the cursor. The legacy camera state (focus + yaw/pitch/roll + view offset)
// is kept: with R the view rotation and eye=(ViewOffsetX, ViewOffsetY,
// CameraDistance), a pivot P stays fixed on screen while R changes to R'
// when eye' = eye + (R' - R)(P - focus). Zoom scales eye toward q=R(P-focus).
// Scoped to model mode without camera follow; camera mode keeps legacy
// handling so keyframed camera data is never touched by navigation.
// ---------------------------------------------------------------------------

struct NavVec {
    float x, y, z;
    NavVec operator+(NavVec o) const { return {x + o.x, y + o.y, z + o.z}; }
    NavVec operator-(NavVec o) const { return {x - o.x, y - o.y, z - o.z}; }
    NavVec operator*(float s) const { return {x * s, y * s, z * s}; }
};

float NavDot(NavVec a, NavVec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
NavVec NavCross(NavVec a, NavVec b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

// Row-vector convention, matching D3DX: result = v * m.
NavVec NavTransform(NavVec v, const d3dx::D3DXMATRIXF& m) {
    return {v.x * m.m[0][0] + v.y * m.m[1][0] + v.z * m.m[2][0],
            v.x * m.m[0][1] + v.y * m.m[1][1] + v.z * m.m[2][1],
            v.x * m.m[0][2] + v.y * m.m[1][2] + v.z * m.m[2][2]};
}

NavVec NavTransformTranspose(NavVec v, const d3dx::D3DXMATRIXF& m) {
    return {v.x * m.m[0][0] + v.y * m.m[0][1] + v.z * m.m[0][2],
            v.x * m.m[1][0] + v.y * m.m[1][1] + v.z * m.m[1][2],
            v.x * m.m[2][0] + v.y * m.m[2][1] + v.z * m.m[2][2]};
}

d3dx::D3DXMATRIXF NavRotation(MMDApp& app) {
    d3dx::D3DXMATRIXF rotation{}, axis{}, attachment{};
    d3dx::Api::rotY(&rotation, app.CameraYaw());
    d3dx::Api::rotX(&axis, app.CameraPitch());
    d3dx::Api::multiply(&rotation, &rotation, &axis);
    d3dx::Api::rotZ(&axis, app.CameraRoll());
    d3dx::Api::multiply(&rotation, &rotation, &axis);
    const D3DMATRIX& basis = app.CameraAttachmentBasis();
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col)
            attachment.m[row][col] = basis.m[row][col];
    d3dx::Api::multiply(&rotation, &attachment, &rotation);
    return rotation;
}

NavVec NavFocus(MMDApp& app) {
    const auto* model = app.SelectedModelSlot() < kModelSlotCount ? app.SelectedModel() : nullptr;
    if (!model || !model->boneTable)
        return {0, 0, 0};
    if (app.CameraReferenceMode() == CameraAttachmentReference::ModelRoot &&
        static_cast<unsigned>(model->centerBone) < model->boneCount) {
        const auto& matrix = model->boneTable[model->centerBone].matInit;
        return {matrix[12], matrix[13], matrix[14]};
    }
    if (app.CameraReferenceMode() == CameraAttachmentReference::SelectedBone) {
        const int index = model->selectedBone;
        if (index >= 0 && static_cast<unsigned>(index) < model->boneCount) {
            const auto& matrix = model->boneTable[index].matInit;
            return {matrix[12], matrix[13], matrix[14]};
        }
    }
    return {0, 0, 0};
}

NavVec NavEye(MMDApp& app) {
    return {app.ViewOffsetX(), app.ViewOffsetY(), app.CameraDistance()};
}

void NavSetEye(MMDApp& app, NavVec eye) {
    app.ViewOffsetX() = eye.x;
    app.ViewOffsetY() = eye.y;
    app.CameraDistance() = eye.z;
}

bool NavEnabled(const MMDApp& app) {
    return !app.CameraMode() && !CameraFollowsParent(app) && ViewportInputEnabled(app);
}

// Nearest polygon point under the cursor across visible models, using the
// CPU skinned-position cache. Falls back to the selected/center bone, then
// the focus point.
NavVec NavPickPivot(MMDApp& app) {
    const RECT view = app.ViewportRect();
    const float width = static_cast<float>(view.right - view.left);
    const float height = static_cast<float>(view.bottom - view.top);
    const NavVec focus = NavFocus(app);
    if (width <= 0 || height <= 0)
        return focus;
    const float ndcX = 2.0f * (app.MouseX() - view.left) / width - 1.0f;
    const float ndcY = 1.0f - 2.0f * (app.MouseY() - view.top) / height;
    constexpr float kDegToRad = 0.01745329238474369f;
    const float tanHalf = std::tan(app.CameraFov() * kDegToRad * 0.5f);
    const float aspect = width / height;
    const auto rotation = NavRotation(app);
    const NavVec dirCam{ndcX * tanHalf * aspect, ndcY * tanHalf, 1.0f};
    const NavVec origin = focus + NavTransformTranspose(NavEye(app), rotation);
    const NavVec dir = NavTransformTranspose(dirCam, rotation);

    float bestT = 1e30f;
    NavVec best = focus;
    bool found = false;
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        const auto* model = app.ModelSlot(slot);
        if (!model || !model->loadComplete || !model->indices || model->indexCount < 3)
            continue;
        std::uint32_t count = 0;
        const float* positions = SkinnedModelPositions(model, count);
        if (!positions || count == 0)
            continue;
        for (std::uint32_t i = 0; i + 2 < model->indexCount; i += 3) {
            const std::int32_t ia = model->indices[i];
            const std::int32_t ib = model->indices[i + 1];
            const std::int32_t ic = model->indices[i + 2];
            if (ia < 0 || ib < 0 || ic < 0 || static_cast<std::uint32_t>(ia) >= count ||
                static_cast<std::uint32_t>(ib) >= count ||
                static_cast<std::uint32_t>(ic) >= count)
                continue;
            const NavVec a{positions[ia * 3], positions[ia * 3 + 1], positions[ia * 3 + 2]};
            const NavVec b{positions[ib * 3], positions[ib * 3 + 1], positions[ib * 3 + 2]};
            const NavVec c{positions[ic * 3], positions[ic * 3 + 1], positions[ic * 3 + 2]};
            const NavVec e1 = b - a;
            const NavVec e2 = c - a;
            const NavVec p = NavCross(dir, e2);
            const float det = NavDot(e1, p);
            if (std::fabs(det) < 1e-12f)
                continue;
            const float inv = 1.0f / det;
            const NavVec tv = origin - a;
            const float u = NavDot(tv, p) * inv;
            if (u < 0.0f || u > 1.0f)
                continue;
            const NavVec q = NavCross(tv, e1);
            const float v = NavDot(dir, q) * inv;
            if (v < 0.0f || u + v > 1.0f)
                continue;
            const float t = NavDot(e2, q) * inv;
            if (t > 0.0f && t < bestT) {
                bestT = t;
                best = origin + dir * t;
                found = true;
            }
        }
    }
    if (found)
        return best;
    // No polygon under the cursor: use the ground point under it.
    if (std::fabs(dir.y) > 1e-8f) {
        const float t = -origin.y / dir.y;
        if (t > 0.0f)
            return origin + dir * t;
    }
    const auto* model = app.SelectedModel();
    if (model && model->boneTable) {
        const int index = model->selectedBone >= 0 ? model->selectedBone : model->centerBone;
        if (index >= 0 && static_cast<unsigned>(index) < model->boneCount) {
            const auto& matrix = model->boneTable[index].matInit;
            return {matrix[12], matrix[13], matrix[14]};
        }
    }
    return focus;
}

enum class NavMode { None, Orbit, Pan, Zoom };

struct NavState {
    NavMode mode = NavMode::None;
    NavVec pivot{0, 0, 0};
};

NavState& Nav() {
    static NavState state;
    return state;
}

float NavPanScale(MMDApp& app, NavVec pivot) {
    const RECT view = app.ViewportRect();
    const float height = static_cast<float>(view.bottom - view.top);
    if (height <= 0)
        return 0.05f;
    const auto rotation = NavRotation(app);
    const NavVec q = NavTransform(pivot - NavFocus(app), rotation);
    const float depth = std::max(std::fabs(q.z - NavEye(app).z), 1.0f);
    constexpr float kDegToRad = 0.01745329238474369f;
    return 2.0f * depth * std::tan(app.CameraFov() * kDegToRad * 0.5f) / height;
}

void NavZoomToward(MMDApp& app, NavVec pivot, float scale) {
    const auto rotation = NavRotation(app);
    const NavVec q = NavTransform(pivot - NavFocus(app), rotation);
    const NavVec eye = NavEye(app);
    NavSetEye(app, q - (q - eye) * scale);
}

bool ConsumeIndustryViewportNavigation(MMDApp* app) {
    auto& nav = Nav();
    const bool leftDown = app->LeftMouseButtonState() == key::Pressed ||
                          app->LeftMouseButtonState() == key::Held;
    const bool middleDown = app->MiddleMouseButtonState() == key::Pressed ||
                            app->MiddleMouseButtonState() == key::Held;
    const bool rightDown = app->RightMouseButtonState() == key::Pressed ||
                           app->RightMouseButtonState() == key::Held;

    if (nav.mode == NavMode::None) {
        if (!NavEnabled(*app) || !app->AltModifierActive())
            return false;
        const RECT view = app->ViewportRect();
        if (app->MouseX() <= view.left || app->MouseX() >= view.right ||
            app->MouseY() <= view.top || app->MouseY() >= view.bottom)
            return false;
        if (app->LeftMouseButtonState() == key::Pressed)
            nav.mode = NavMode::Orbit;
        else if (app->MiddleMouseButtonState() == key::Pressed)
            nav.mode = NavMode::Pan;
        else if (app->RightMouseButtonState() == key::Pressed)
            nav.mode = NavMode::Zoom;
        else
            return false;
        nav.pivot = NavPickPivot(*app);
        return true; // consume the press frame; delta starts next frame
    }

    const bool stillDown = (nav.mode == NavMode::Orbit && leftDown) ||
                           (nav.mode == NavMode::Pan && middleDown) ||
                           (nav.mode == NavMode::Zoom && rightDown);
    if (!stillDown) {
        nav.mode = NavMode::None;
        return false;
    }

    const int dx = app->MouseX() - app->PreviousMouseX();
    const int dy = app->MouseY() - app->PreviousMouseY();
    if (dx != 0 || dy != 0) {
        if (nav.mode == NavMode::Orbit) {
            const auto before = NavRotation(*app);
            constexpr float kOrbit = 0.0065f;
            app->CameraYaw() = static_cast<float>(app->CameraYaw() - dx * kOrbit);
            app->CameraPitch() = static_cast<float>(app->CameraPitch() - dy * kOrbit);
            const auto after = NavRotation(*app);
            const NavVec rel = nav.pivot - NavFocus(*app);
            NavSetEye(*app, NavEye(*app) + NavTransform(rel, after) - NavTransform(rel, before));
        } else if (nav.mode == NavMode::Pan) {
            const float scale = NavPanScale(*app, nav.pivot);
            app->ViewOffsetX() = static_cast<float>(app->ViewOffsetX() - dx * scale);
            app->ViewOffsetY() = static_cast<float>(app->ViewOffsetY() + dy * scale);
        } else {
            NavZoomToward(*app, nav.pivot, std::exp(dy * 0.005f));
        }
        PostViewRefresh(app);
    }
    return true;
}

bool ZoomViewportToCursor(MMDApp* app, short wheel) {
    if (!NavEnabled(*app))
        return false;
    const RECT view = app->ViewportRect();
    if (app->MouseX() <= view.left || app->MouseX() >= view.right ||
        app->MouseY() <= view.top || app->MouseY() >= view.bottom)
        return false;
    NavZoomToward(*app, NavPickPivot(*app), std::exp(-wheel * 0.0008f));
    PostViewRefresh(app);
    return true;
}

namespace {
// View drags only count when the press started inside the viewport;
// starting on the timeline must not move the view.
bool DragStartedInViewport(MMDApp* app, std::int32_t buttonState, bool& latched) {
    if (buttonState == key::Pressed) {
        const RECT view = app->ViewportRect();
        latched = app->MouseX() > view.left && app->MouseX() < view.right &&
                  app->MouseY() > view.top && app->MouseY() < view.bottom;
    }
    if (buttonState == key::Released || buttonState == key::Up)
        latched = false;
    return latched;
}
} // namespace

void ConsumeRightButtonDrag(MMDApp* app) {
    static bool startedInViewport = false;
    if (!DragStartedInViewport(app, app->RightMouseButtonState(), startedInViewport))
        return;
    if (app->RightMouseButtonHeld() && ViewportInputEnabled(*app)) {
        if (IsEditingCameraFollowTarget(*app))
            SetCameraFollowHintHighlighted(app, true);
        else
            DragCamera(app);
    }
    if (app->RightMouseButtonState() == 2 && ViewportInputEnabled(*app) &&
        IsEditingCameraFollowTarget(*app))
        SetCameraFollowHintHighlighted(app, false);
}

void ConsumeMiddleButtonPan(MMDApp* app) {
    static bool startedInViewport = false;
    if (!DragStartedInViewport(app, app->MiddleMouseButtonState(), startedInViewport))
        return;
    if (app->MiddleMouseButtonHeld() && ViewportInputEnabled(*app))
        PanViewport(app, PanSource::MiddleButton);
    // Updating the readouts can synchronously deliver a button release.
    if (app->MiddleMouseButtonState() == 2 && ViewportInputEnabled(*app) &&
        IsEditingCameraFollowTarget(*app))
        SetCameraFollowHintHighlighted(app, false);
}

void ApplyViewPreset(MMDApp& app, ViewPreset preset) {
    if (IsEditingCameraFollowTarget(app))
        return;
    // Viewpoint presets reset the FOV (camera keyframes may have changed
    // it); the angle is configurable in 設定 (default 30).
    LoadViewPresetFov();
    app.CameraFov() = ViewPresetFov();
    if (HWND window = app.MainWindow()) {
        SendDlgItemMessageA(window, panel::kFovSlider, TBM_SETPOS, TRUE,
                            static_cast<int>(app.CameraFov()));
        char text[16] = {};
        sprintf_s(text, "%3d", static_cast<int>(app.CameraFov()));
        SetDlgItemTextA(window, panel::kFovEdit, text);
    }

    float pitch = 0.0f, yaw = 0.0f;
    switch (preset) {
    case ViewPreset::Front:
        break;
    case ViewPreset::Back:
        yaw = kViewHalfTurn;
        break;
    case ViewPreset::Left:
        yaw = kViewQuarterTurn;
        break;
    case ViewPreset::Right:
        yaw = -kViewQuarterTurn;
        break;
    case ViewPreset::Top:
        pitch = -kViewQuarterTurn;
        break;
    case ViewPreset::Bottom:
    case ViewPreset::CloseUp:
        pitch = kViewQuarterTurn;
        break;
    }

    if (!app.CameraMode()) {
        app.ViewOffsetX() = 0.0f;
        if (preset == ViewPreset::Bottom) {
            app.CameraAttachmentTransformSuppressed() = 0;
            app.ViewOffsetY() = 0.0f;
            ReloadModels(&app);
            PostModelReload(&app);
            return;
        }
        if (CameraFollowsParent(app))
            app.CameraAttachmentTransformSuppressed() = 1;
        const bool center = app.CameraReferenceMode() == CameraAttachmentReference::SelectedBone;
        app.ViewOffsetY() = pitch == 0.0f && !center ? 10.0f : 0.0f;
        ResetCameraBasis(app);
    }
    app.CameraDistance() = !app.CameraMode() && preset == ViewPreset::CloseUp ? -30.0f : -45.0f;
    app.CameraPitch() = pitch;
    app.CameraYaw() = yaw;
    app.CameraRoll() = 0.0f;
}

void ConsumeNumpadViewPresets(MMDApp* app, const KeyboardInputContext& input) {
    if (!ViewportInputEnabled(*app) || app->PlaybackActive() || !input.focusNotInPanelEdit)
        return;

    // Multiple keys can be pressed in one frame. Process the reload before the close-up.
    static constexpr struct {
        int number;
        ViewPreset preset;
    } shortcuts[] = {
        {2, ViewPreset::Front}, {4, ViewPreset::Left}, {6, ViewPreset::Right},
        {8, ViewPreset::Back},  {5, ViewPreset::Top},  {0, ViewPreset::Bottom},
        {1, ViewPreset::CloseUp},
    };
    for (const auto& shortcut : shortcuts) {
        if (app->state.numpadKeyState[shortcut.number] != key::Pressed)
            continue;
        ApplyViewPreset(*app, shortcut.preset);
        if (app->CameraMode())
            SelectTimelineTrack(GlobalTimelineTrack::Camera);
        PostViewRefresh(app);
    }
}

} // namespace mikudancestudio
