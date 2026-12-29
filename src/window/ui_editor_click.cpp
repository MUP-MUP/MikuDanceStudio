// Timeline, track list and interpolation curve mouse input.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commctrl.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>

#include "timeline_selection.hpp"
#include "interpolation_panel.hpp"
#include "panel_input.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/timeline_selection_grid.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"

namespace mikudancestudio {

namespace {
void ToggleTimelineGroup(MMDApp& app, int row) {
    if (app.CameraMode() || !app.SelectedModel() || row >= kTimelineHitGridStride)
        return;
    auto& model = *app.SelectedModel();
    const auto group = static_cast<std::int8_t>(model.boneListRowType[row]);
    if (group > 0) {
        auto& expanded = model.displayGroups[group].flags;
        expanded = !expanded;
        RebuildTimelineTrackPanel(&app);
    }
}

void ClickGlobalTrackName(MMDApp& app, int row) {
    if (!app.ShiftModifierActive()) {
        for (int i = 0; i < mdl::kAccessorySlotCount; ++i)
            if (auto* accessory = app.AccessorySlot(i))
                accessory->rowSelected = 0;
        app.ClearGlobalTimelineTrackSelection();
    }
    if (row < kTimelineFixedTracks) {
        auto& selected = app.GlobalTrackSelected(static_cast<GlobalTimelineTrack>(row));
        selected = !selected;
        RebuildTimelineTrackPanel(&app);
        return;
    }
    const int track = row - kTimelineFixedTracks;
    if (track >= kTimelineHitGridStride)
        return;
    const int slot = app.state.jointLineMap[track];
    if (slot >= 0 && slot < mdl::kAccessorySlotCount && app.AccessorySlot(slot)) {
        auto& accessory = *app.AccessorySlot(slot);
        accessory.rowSelected = !accessory.rowSelected;
        if (accessory.rowSelected)
            app.SelectedAccessorySlot() = static_cast<std::uint8_t>(slot);
        RebuildTimelineTrackPanel(&app);
        if (accessory.rowSelected) {
            SendDlgItemMessageA(static_cast<HWND>(app.Hwnd()), panel::kAccessoryCombo, CB_SETCURSEL,
                                accessory.order, 0);
            SyncAccessoryEditPanel(&app);
        }
    }
    InvalidateSelectionReadouts(&app);
}

void ShowSelectedMorph(HWND window, mdl::ModelRecord& model, int index) {
    const auto& morph = model.morphs[index];
    const auto lane = static_cast<unsigned>(morph.panel) - 1;
    if (lane >= std::size(panel::kMorphRows))
        return;
    model.selectedMorphs[lane] = index;
    const auto& ids = panel::kMorphRows[lane];
    const HWND combo = GetDlgItem(window, ids.combo);
    const auto count = SendMessageA(combo, CB_GETCOUNT, 0, 0);
    for (int i = 0; i < count; ++i) {
        char name[100]{};
        const auto length = SendMessageA(combo, CB_GETLBTEXTLEN, i, 0);
        if (length < 0 || length >= static_cast<LRESULT>(sizeof name))
            continue;
        SendMessageA(combo, CB_GETLBTEXT, i, reinterpret_cast<LPARAM>(name));
        if (!std::strcmp(name, morph.name) || !std::strcmp(name, morph.nameEn))
            SendMessageA(combo, CB_SETCURSEL, i, 0);
    }
    panel::ShowMorphWeight(window, ids, morph.value);
}

// Anchor row for Shift range selection (identity, not row number, so
// scrolling / collapsing between clicks does not lose it).
struct TrackAnchor {
    const mdl::ModelRecord* model = nullptr;
    int record = -999; // boneListRowRecord value
    int group = 0;     // boneListRowType value
};
TrackAnchor g_trackAnchor;

void ClearModelTrackSelection(mdl::ModelRecord& model) {
    std::fill_n(model.boneSelection, model.boneCount, 0);
    for (int i = 0; i < model.facialFrameCount; ++i)
        model.displayFrames[i].selected = 0;
    model.displayKeyframesPresent = 0;
}

// Apply one timeline row to the selection: toggle (plain/Ctrl click) or
// set selected (Shift range). Returns the bone index if a bone row was hit.
int ApplyTrackRow(MMDApp& app, mdl::ModelRecord& model, int row, bool setOnly) {
    const int index = model.boneListRowRecord[row];
    const auto group = static_cast<std::int8_t>(model.boneListRowType[row]);
    int hitBone = -1;
    if (index >= 0) {
        auto& selected = model.boneSelection[index];
        selected = setOnly ? 1 : !selected;
        if (selected) {
            model.selectedBone = index;
            hitBone = index;
        } else if (model.selectedBone == index) {
            model.selectedBone = -1;
        }
    } else if (index != -999) {
        const int morph = -1 - index;
        for (int i = 0; i < model.facialFrameCount; ++i) {
            auto& face = model.displayFrames[i];
            if (face.targetIndex != morph)
                continue;
            face.selected = setOnly ? 1 : !face.selected;
            if (face.selected)
                ShowSelectedMorph(static_cast<HWND>(app.Hwnd()), model, morph);
            break;
        }
    }
    if (group == 1) {
        model.displayKeyframesPresent =
            setOnly ? 1 : !model.displayKeyframesPresent;
    } else if (group == 2) {
        for (int i = 0; i < model.facialFrameCount; ++i) {
            auto& face = model.displayFrames[i];
            face.selected = setOnly ? 1 : !face.selected;
        }
    } else if (group > 0) {
        for (std::uint32_t i = 0; i < model.displayBoneCount; ++i) {
            const auto& member = model.displayBones[i];
            if (member.groupIndex == group) {
                auto& selected = model.boneSelection[member.targetIndex];
                selected = setOnly ? 1 : !selected;
            }
        }
    }
    return hitBone;
}

void ClickModelTrackName(MMDApp& app, mdl::ModelRecord& model, int row) {
    if (row >= kTimelineHitGridStride)
        return;
    const bool ctrl = app.CtrlModifierActive();
    const bool shift = app.ShiftModifierActive();

    if (shift && g_trackAnchor.model == &model) {
        // Range select between the anchor row and the clicked row in
        // current display order. Ctrl+Shift adds to the existing selection.
        int anchorRow = -1;
        for (int i = 0; i < kTimelineHitGridStride; ++i) {
            if (model.boneListRowRecord[i] == g_trackAnchor.record &&
                static_cast<std::int8_t>(model.boneListRowType[i]) == g_trackAnchor.group) {
                anchorRow = i;
                break;
            }
        }
        if (anchorRow >= 0) {
            if (!ctrl)
                ClearModelTrackSelection(model);
            const int first = std::min(anchorRow, row);
            const int last = std::max(anchorRow, row);
            for (int i = first; i <= last; ++i)
                ApplyTrackRow(app, model, i, true);
            ApplyTrackRow(app, model, row, true); // clicked row becomes active
            RebuildTimelineTrackPanel(&app);
            InvalidateSelectionReadouts(&app);
            return;
        }
    }

    if (!ctrl)
        ClearModelTrackSelection(model);
    ApplyTrackRow(app, model, row, false);
    g_trackAnchor = {&model, model.boneListRowRecord[row],
                     static_cast<std::int8_t>(model.boneListRowType[row])};
    RebuildTimelineTrackPanel(&app);
    InvalidateSelectionReadouts(&app);
}

} // namespace

void HandleLButtonDown(MMDApp* app) {
    if (app->FullscreenMode())
        return;

    const HWND hwnd = static_cast<HWND>(app->Hwnd());
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int x = app->MouseX();
    const int y = app->MouseY();
    const int sidebar = app->SidebarWidth();
    if (!app->FloatingWindow() && OnTimelineSplitter(y)) {
        app->SidebarResizeDragging() = 1;
        app->WindowLayoutReady() = 0;
        return;
    }
    if (y > TimelineFirstTrackY() && y < rc.bottom - kTimelineTrackBottomInset) {
        const int row = TimelineRowAt(y);
        if (x > 4 && x < 20) {
            ToggleTimelineGroup(*app, row);
            return;
        }
        if (x > 20 && x <= kTimelineTrackNameRight) {
            if (app->CameraMode())
                ClickGlobalTrackName(*app, row);
            else if (auto* model = app->SelectedModel())
                ClickModelTrackName(*app, *model, row);
            return;
        }
        if (x > kTimelineTrackNameRight && x < sidebar - kTimelineRightInset) {
            BeginTimelineDrag(*app);
            return;
        }
    }
    if (OnTimelineRuler(x, y, sidebar)) {
        if (!app->PlaybackActive()) {
            app->CameraAttachmentTransformSuppressed() = 0;
            SeekTimelineAtX(app, x);
        }
        return;
    }

    BeginInterpolationDrag(*app, x, y, rc.bottom);
}

void HandleLButtonUp(MMDApp* app) {
    app->SidebarResizeDragging() = 0;
    app->WindowLayoutReady() = 1;
    EndTimelineDrag(*app);
    app->DraggedInterpolationPoint() = InterpolationControlPoint::None;
}

} // namespace mikudancestudio
