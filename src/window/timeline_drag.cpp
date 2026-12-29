#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "timeline_selection.hpp"
#include "window_commands.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/timeline_selection_grid.hpp"
#include "../model/bone_edit_history.hpp"

#include <algorithm>
#include <iterator>
#include <utility>
#include <vector>

namespace mikudancestudio {
namespace {
using Band = TimelineSelectionBand;

// Pre-drag selection snapshot. Shift+drag must restore keys that fall out
// of the current rectangle to their pre-drag state instead of leaving
// every key the rectangle ever touched selected.
struct DragSelectionSnapshot {
    bool valid = false;
    bool cameraMode = false;
    std::vector<int> display, morph, bone;
    std::vector<int> camera, light, shadow, gravity;
    std::vector<std::pair<int, int>> accessory; // slot, index
};
DragSelectionSnapshot g_snapshot;
// Keys marked by the current drag rectangle (including collapsed-group
// members, which have no hit cell). Clearing these plus the snapshot on
// every recompute makes shrinking the rectangle deselect keys that fall
// outside it, for grouped rows too.
std::vector<int> g_touchedDisplay, g_touchedMorph, g_touchedBone;
// Last cell bounds applied during a box drag; unchanged bounds mean the
// selection is unchanged and only the box outline needs repainting.
int g_lastFirstCol = -1, g_lastLastCol = -1, g_lastFirstRow = -1, g_lastLastRow = -1;
int g_lastBoxLeft = 0, g_lastBoxTop = 0, g_lastBoxRight = 0, g_lastBoxBottom = 0;

template <class Key, class Flag>
void SnapshotKeys(const Key* keys, std::size_t capacity, Flag flag, std::vector<int>& out) {
    out.clear();
    if (!keys) return;
    for (std::size_t i = 0; i < capacity; ++i)
        if (keys[i].*flag) out.push_back(static_cast<int>(i));
}
template <class Key, class Flag>
void RestoreKeys(Key* keys, Flag flag, const std::vector<int>& indices) {
    if (!keys) return;
    for (int i : indices) keys[i].*flag = 1;
}
// Clear only keys the drag may have marked: snapshot members are restored
// afterwards, so clearing the union of snapshot + visible hit cells is
// enough. Callers clear visible cells; here we clear snapshot indices
// first so off-screen keys touched via grouped rows also reset.
void ClearSnapshotKeys(MMDApp& app) {
    if (!g_snapshot.valid) return;
    if (g_snapshot.cameraMode) {
        auto clear = [](auto* keys, const std::vector<int>& v) {
            if (keys) for (int i : v) keys[i].selected = 0;
        };
        clear(app.CameraKeys(), g_snapshot.camera);
        clear(app.LightKeys(), g_snapshot.light);
        clear(app.ShadowKeys(), g_snapshot.shadow);
        clear(app.GravityKeys(), g_snapshot.gravity);
        for (auto& [slot, i] : g_snapshot.accessory)
            if (auto* keys = app.AccessoryKeys(slot)) keys[i].selected = 0;
    } else if (auto* model = app.SelectedModel()) {
        auto clear = [](auto* keys, const std::vector<int>& v) {
            for (int i : v) keys[i].allocated = 0;
        };
        clear(model->displayKeys, g_snapshot.display);
        clear(model->morphKeys, g_snapshot.morph);
        clear(model->boneKeys, g_snapshot.bone);
    }
}
void ClearTouchedKeys(MMDApp& app) {
    if (auto* model = app.SelectedModel()) {
        for (int i : g_touchedDisplay) model->displayKeys[i].allocated = 0;
        for (int i : g_touchedMorph) model->morphKeys[i].allocated = 0;
        for (int i : g_touchedBone) model->boneKeys[i].allocated = 0;
    }
    g_touchedDisplay.clear(); g_touchedMorph.clear(); g_touchedBone.clear();
}
void RestoreSnapshotKeys(MMDApp& app) {
    if (!g_snapshot.valid) return;
    if (g_snapshot.cameraMode) {
        RestoreKeys(app.CameraKeys(), &mdl::CameraKey::selected, g_snapshot.camera);
        RestoreKeys(app.LightKeys(), &mdl::LightKey::selected, g_snapshot.light);
        RestoreKeys(app.ShadowKeys(), &mdl::SelfShadowKey::selected, g_snapshot.shadow);
        RestoreKeys(app.GravityKeys(), &mdl::GravityKey::selected, g_snapshot.gravity);
        for (auto& [slot, i] : g_snapshot.accessory)
            if (auto* keys = app.AccessoryKeys(slot)) keys[i].selected = 1;
    } else if (auto* model = app.SelectedModel()) {
        RestoreKeys(model->displayKeys, &mdl::DisplayKey::allocated, g_snapshot.display);
        RestoreKeys(model->morphKeys, &mdl::MorphKey::allocated, g_snapshot.morph);
        RestoreKeys(model->boneKeys, &mdl::BoneKey::allocated, g_snapshot.bone);
    }
}
void TakeSnapshot(MMDApp& app) {
    g_snapshot = {};
    g_snapshot.valid = true;
    g_snapshot.cameraMode = app.CameraMode() != 0;
    g_lastFirstCol = g_lastLastCol = g_lastFirstRow = g_lastLastRow = -1;
    g_touchedDisplay.clear(); g_touchedMorph.clear(); g_touchedBone.clear();
    if (g_snapshot.cameraMode) {
        SnapshotKeys(app.CameraKeys(), mdl::kTimelineKeyCapacity, &mdl::CameraKey::selected, g_snapshot.camera);
        SnapshotKeys(app.LightKeys(), mdl::kTimelineKeyCapacity, &mdl::LightKey::selected, g_snapshot.light);
        SnapshotKeys(app.ShadowKeys(), mdl::kTimelineKeyCapacity, &mdl::SelfShadowKey::selected, g_snapshot.shadow);
        SnapshotKeys(app.GravityKeys(), mdl::kTimelineKeyCapacity, &mdl::GravityKey::selected, g_snapshot.gravity);
        for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot)
            if (auto* keys = app.AccessoryKeys(slot))
                for (std::size_t i = 0; i < mdl::kTimelineKeyCapacity; ++i)
                    if (keys[i].selected) g_snapshot.accessory.emplace_back(slot, static_cast<int>(i));
    } else if (auto* model = app.SelectedModel()) {
        SnapshotKeys(model->displayKeys, mdl::kDisplayKeyCapacity, &mdl::DisplayKey::allocated, g_snapshot.display);
        SnapshotKeys(model->morphKeys, mdl::kMorphKeyCapacity, &mdl::MorphKey::allocated, g_snapshot.morph);
        SnapshotKeys(model->boneKeys, mdl::kBoneKeyCapacity, &mdl::BoneKey::allocated, g_snapshot.bone);
    }
}

void ClickKey(MMDApp& app, std::uint8_t& selected) {
    if (app.ShiftModifierActive()) {
        selected = !selected;
    } else if (selected) {
        app.DraggingTimelineKeys() = 1;
    } else {
        if (app.CameraMode())
            ClearGlobalTimelineKeySelection(app);
        else
            ClearModelTimelineKeySelection(app);
        selected = 1;
    }
}

std::uint8_t* AccessorySelection(MMDApp& app, std::size_t cell, int row) {
    const int index = app.state.rowHitAcc[cell];
    const int slot = app.state.jointLineMap[row];
    if (index < 0 || slot < 0 || slot >= mdl::kAccessorySlotCount)
        return nullptr;
    auto* keys = app.AccessoryKeys(slot);
    return keys ? &keys[index].selected : nullptr;
}

std::uint8_t* GlobalSelection(MMDApp& app, int column, int row) {
    const auto selected = [column](const auto& hits, auto* keys) -> std::uint8_t* {
        const int index = hits[column];
        return index < 0 || !keys ? nullptr : &keys[index].selected;
    };
    switch (row) {
    case 0:
        return selected(app.state.rowHitBand0, app.CameraKeys());
    case 1:
        return selected(app.state.rowHitBand1, app.LightKeys());
    case 2:
        return selected(app.state.rowHitBand2, app.ShadowKeys());
    case 3:
        return selected(app.state.rowHitBand3, app.GravityKeys());
    default:
        return AccessorySelection(app, TimelineCell(column, row - kTimelineFixedTracks),
                                  row - kTimelineFixedTracks);
    }
}

void ClickModelCell(MMDApp& app, mdl::ModelRecord& model, int column, int row) {
    const auto cell = TimelineCell(column, row);
    const int display = app.state.rowHitIk[cell];
    const int morph = app.state.rowHitMorph[cell];
    const int bone = app.state.rowHitBone[cell];
    const auto click = [&](auto* keys, int hit, bool grouped) {
        if (hit > 0 || hit == kTimelineRootHit)
            ClickKey(app, keys[hit == kTimelineRootHit ? 0 : hit].allocated);
        else if (grouped && (hit == kTimelineSelectedGroup || hit == kTimelineUnselectedGroup))
            StageModelTimelineRangeCell(app, hit, column, row, app.ShiftModifierActive());
    };
    click(model.displayKeys, display, false);
    click(model.morphKeys, morph, true);
    click(model.boneKeys, bone, true);
    if (!display && !morph && !bone && !app.ShiftModifierActive())
        ClearModelTimelineKeySelection(app);
}

// Selection bounds use the midpoint of each cell. At an exact midpoint the
// lower edge includes the preceding cell and the upper edge stays exclusive.
struct CellRange {
    int first;
    int last;
};

CellRange SelectionBounds(int lo, int hi, int origin, int pitch) {
    const int half = pitch / 2;
    lo -= origin - half;
    hi -= origin - half;
    const int first = lo / pitch - (lo % pitch <= half);
    const int last = hi / pitch + (hi % pitch > half);
    return {std::max(0, first), std::min(kTimelineHitGridStride, last)};
}

void MarkGlobalRows(MMDApp& app, CellRange columns, int top, int bottom, CellRange accessories,
                    std::uint8_t mark) {
    for (int row = 0; row < kTimelineFixedTracks; ++row) {
        const int y = TimelineFirstTrackY() + row * kTimelineTrackRowHeight;
        if (bottom < y || top > y + kTimelineTrackRowHeight)
            continue;
        for (int column = columns.first; column < columns.last; ++column)
            if (auto* selected = GlobalSelection(app, column, row))
                *selected = mark;
    }
    VisitTimelineSelectionCells(columns.first, columns.last, accessories.first, accessories.last,
                                [&](std::size_t cell, int row) {
                                    if (auto* selected = AccessorySelection(app, cell, row))
                                        *selected = mark;
                                });
}

void SelectGlobalBox(MMDApp& app, CellRange columns, int top, int bottom) {
    {
        constexpr CellRange all{0, kTimelineHitGridStride};
        MarkGlobalRows(app, all, TimelineFirstTrackY(), TimelineFirstAccessoryY(), all, 0);
        ClearSnapshotKeys(app);
        if (app.ShiftModifierActive())
            RestoreSnapshotKeys(app);
    }
    const auto rows =
        SelectionBounds(top, bottom, TimelineFirstAccessoryY(), kTimelineTrackRowHeight);
    MarkGlobalRows(app, columns, top, bottom, rows, !app.CtrlModifierActive());
}

void SelectModelBox(MMDApp& app, mdl::ModelRecord& model, CellRange columns, CellRange rows) {
    ClearTouchedKeys(app);
    ClearSnapshotKeys(app);
    model.displayKeys[0].allocated = 0;
    model.boneKeys[0].allocated = 0;
    if (app.ShiftModifierActive())
        RestoreSnapshotKeys(app);
    const auto mark = static_cast<std::uint8_t>(!app.CtrlModifierActive());
    const auto select = [mark](auto* keys, int hit, std::vector<int>& touched) {
        if (hit > 0 || hit == kTimelineRootHit) {
            const int index = hit == kTimelineRootHit ? 0 : hit;
            keys[index].allocated = mark;
            touched.push_back(index);
        }
    };
    VisitTimelineSelectionCells(columns.first, columns.last, rows.first, rows.last,
                                [&](std::size_t cell, int) {
                                    select(model.displayKeys, app.state.rowHitIk[cell], g_touchedDisplay);
                                    select(model.morphKeys, app.state.rowHitMorph[cell], g_touchedMorph);
                                    select(model.boneKeys, app.state.rowHitBone[cell], g_touchedBone);
                                });
    // Collapsed (grouped) rows: mark every member key in the rectangle
    // here and record it as touched, instead of relying on PanelPaint,
    // so the next recompute can clear members that fall outside.
    const int scroll = app.state.timelineStartFrame;
    const auto markGrouped = [&](auto* keys, std::uint32_t count, const auto& links,
                                 std::vector<int>& touched) {
        for (std::uint32_t i = 0; i < count; ++i) {
            const int link = links[i];
            if (link >= 0) continue;
            const int row = -link;
            if (row < rows.first || row >= rows.last) continue;
            int index = static_cast<int>(i);
            do {
                auto& key = keys[index];
                const int column = static_cast<int>(key.frame) - scroll;
                if (column >= columns.last) break;
                if (column >= columns.first) {
                    key.allocated = mark;
                    touched.push_back(index);
                }
                index = static_cast<int>(key.next);
            } while (index);
        }
    };
    markGrouped(model.morphKeys, model.morphCount, model.morphTimelineRows, g_touchedMorph);
    markGrouped(model.boneKeys, model.boneCount, model.boneTimelineRows, g_touchedBone);
    app.TimelineRangeFirstColumn() = columns.first;
    app.TimelineRangeLastColumn() = columns.last;
    app.TimelineRangeFirstRow() = rows.first;
    app.TimelineRangeLastRow() = rows.last;
}

void UpdateSelectionBox(MMDApp& app) {
    const int x = app.SelectionBoxAnchorX() + kTimelinePanelLeft;
    const int y = app.SelectionBoxAnchorY() + TimelinePanelTop();
    const int top = std::min(y, app.MouseY());
    const int bottom = std::max(y, app.MouseY());
    auto columns = SelectionBounds(std::min(x, app.MouseX()), std::max(x, app.MouseX()),
                                   kTimelineFirstFrameX, kTimelineFrameColumnWidth);
    // MMD uses the pixel limit here even though the range is already in columns.
    columns.last = std::min(columns.last, app.SidebarWidth() - kTimelineBoxRightInset);
    const auto rows =
        SelectionBounds(top, bottom, TimelineFirstTrackY(), kTimelineTrackRowHeight);
    // Selection only depends on the cell bounds. If they are unchanged,
    // skip the full panel repaint (background, ruler, every key marker)
    // and repaint just the union of the old/new box outlines; the box is
    // drawn as a WM_PAINT overlay.
    // Invalidate using the exact clamped rectangle WM_PAINT draws;
    // using the raw mouse box left ghost edges when the mouse was
    // beyond the clamp bounds.
    RECT client{};
    GetClientRect(static_cast<HWND>(app.Hwnd()), &client);
    const int drawMx = std::clamp(app.MouseX(), 97, app.SidebarWidth() - 16);
    const int drawMy = std::clamp(app.MouseY(), TimelineOriginY() + 67,
                                  static_cast<int>(client.bottom) - 251);
    const int boxLeft = std::min(x, drawMx), boxRight = std::max(x, drawMx);
    const int boxTop = std::min(y, drawMy), boxBottom = std::max(y, drawMy);
    if (columns.first == g_lastFirstCol && columns.last == g_lastLastCol &&
        rows.first == g_lastFirstRow && rows.last == g_lastLastRow) {
        RECT rc{std::min(boxLeft, g_lastBoxLeft) - 2, std::min(boxTop, g_lastBoxTop) - 2,
                std::max(boxRight, g_lastBoxRight) + 3, std::max(boxBottom, g_lastBoxBottom) + 3};
        InvalidateRect(static_cast<HWND>(app.Hwnd()), &rc, FALSE);
        g_lastBoxLeft = boxLeft; g_lastBoxTop = boxTop;
        g_lastBoxRight = boxRight; g_lastBoxBottom = boxBottom;
        return;
    }
    g_lastFirstCol = columns.first; g_lastLastCol = columns.last;
    g_lastFirstRow = rows.first; g_lastLastRow = rows.last;
    g_lastBoxLeft = boxLeft; g_lastBoxTop = boxTop;
    g_lastBoxRight = boxRight; g_lastBoxBottom = boxBottom;
    if (app.CameraMode())
        SelectGlobalBox(app, columns, top, bottom);
    else if (auto* model = app.SelectedModel())
        SelectModelBox(app, *model, columns, rows);
    else
        return;
    PanelPaint(&app);
    app.ClearTimelineRange();
}

template <class Key>
void MoveKey(Key* keys, int index, int originalFrame, int delta, std::uint32_t& lastFrame) {
    auto& key = keys[index];
    const int target = static_cast<int>(static_cast<std::uint32_t>(originalFrame) + delta);
    if (delta == 0) {
        key.frame = originalFrame;
    } else if (delta < 0) {
        const int first = static_cast<int>(keys[key.previous].frame + 1);
        if (target <= first)
            key.frame = first;
        else if (target > 0)
            key.frame = target;
    } else {
        key.frame =
            key.next ? std::min(target, static_cast<int>(keys[key.next].frame - 1)) : target;
        lastFrame = std::max(lastFrame, key.frame);
    }
}

void CaptureDragSelection(MMDApp& app) {
    app.ReleaseTimelineSelectionRecords();
    if (app.CameraMode()) {
        CollectGlobalTimelineSelection(app);
        return;
    }
    auto& model = *app.SelectedModel();
    const mdl::ModelKeySelection selection(model);
    SnapshotBoneKeys(model, app.CurrentFrame(), selection.bones, static_cast<HWND>(app.Hwnd()));
    CollectModelTimelineSelection(app, selection);
}

void MoveSelectedKeys(MMDApp& app) {
    const int delta =
        (app.MouseX() - app.SelectionBoxAnchorX() - kTimelinePanelLeft) / kTimelineFrameColumnWidth;
    app.SceneModified() = 1;

    // Move the leading key first so the following key sees its updated neighbour.
    const auto moveBand = [&](Band band, auto move) {
        const auto& records = app.TimelineSelectionRecords(band);
        if (delta > 0)
            std::for_each(records.rbegin(), records.rend(), move);
        else
            std::for_each(records.begin(), records.end(), move);
    };
    const auto moveTrack = [&](Band band, auto* keys, int roots, std::uint32_t& lastFrame) {
        moveBand(band, [&](const TimelineSelectionRecord& record) {
            if (record.keyIndex < roots)
                return;
            MoveKey(keys, record.keyIndex, record.originalFrame, delta, lastFrame);
            if (delta > 0)
                app.LastRegisteredFrame() = std::max(app.LastRegisteredFrame(), lastFrame);
        });
    };
    if (app.CameraMode()) {
        auto& last = app.LastRegisteredFrame();
        moveTrack(Band::Camera, app.CameraKeys(), 1, last);
        moveTrack(Band::Light, app.LightKeys(), 1, last);
        moveTrack(Band::SelfShadow, app.ShadowKeys(), 1, last);
        moveTrack(Band::Gravity, app.GravityKeys(), 1, last);
        moveBand(Band::Accessory, [&](const TimelineSelectionRecord& record) {
            if (record.accessoryKeyIndex > 0)
                MoveKey(app.AccessoryKeys(record.accessorySlot), record.accessoryKeyIndex,
                        record.originalFrame, delta, last);
        });
        PanelPaint(&app);
        RefreshGlobalTracks(&app);
    } else if (auto* model = app.SelectedModel()) {
        moveTrack(Band::ModelDisplay, model->displayKeys, 1, model->maxFrame);
        moveTrack(Band::ModelMorph, model->morphKeys, model->morphCount, model->maxFrame);
        moveTrack(Band::ModelBone, model->boneKeys, model->boneCount, model->maxFrame);
        PanelPaint(&app);
        SeekModelFrame(*model, app.CurrentFrame(), app.PlaybackPhysicsMode());
    }
}
} // namespace

void BeginTimelineDrag(MMDApp& app) {
    if (app.PlaybackActive())
        return;
    const int column = TimelineColumnAt(app.MouseX());
    const int row = TimelineRowAt(app.MouseY());
    if (column < 0 || column >= kTimelineHitGridStride || row < 0 ||
        row >= kTimelineHitGridStride + (app.CameraMode() ? kTimelineFixedTracks : 0))
        return;

    app.DraggingTimelineKeys() = 0;
    TakeSnapshot(app); // pre-click state, so shrink restores it exactly
    if (app.CameraMode()) {
        if (auto* selected = GlobalSelection(app, column, row))
            ClickKey(app, *selected);
        else if (!app.ShiftModifierActive())
            ClearGlobalTimelineKeySelection(app);
    } else if (auto* model = app.SelectedModel()) {
        ClickModelCell(app, *model, column, row);
    } else {
        return;
    }

    app.TimelineDragActive() = 1;
    app.SelectionBoxAnchorX() = app.MouseX() - kTimelinePanelLeft;
    app.SelectionBoxAnchorY() = app.MouseY() - TimelinePanelTop();
    if (app.DraggingTimelineKeys()) {
        CaptureDragSelection(app);
    } else if (!app.CameraMode()) {
        // Record keys the initial click toggled/marked (including
        // collapsed-group members) so the first rectangle recompute
        // can clear them if they fall outside the rectangle.
        if (auto* model = app.SelectedModel()) {
            const auto cell = TimelineCell(column, row);
            if (const int hit = app.state.rowHitIk[cell]; hit > 0)
                g_touchedDisplay.push_back(hit);
            if (const int hit = app.state.rowHitMorph[cell]; hit > 0)
                g_touchedMorph.push_back(hit);
            if (const int hit = app.state.rowHitBone[cell]; hit > 0)
                g_touchedBone.push_back(hit);
            const int scroll = app.state.timelineStartFrame;
            const auto recordGrouped = [&](auto* keys, std::uint32_t count, const auto& links,
                                           std::vector<int>& touched) {
                for (std::uint32_t i = 0; i < count; ++i) {
                    if (links[i] != -row) continue;
                    int index = static_cast<int>(i);
                    do {
                        auto& key = keys[index];
                        if (static_cast<int>(key.frame) - scroll > column) break;
                        if (static_cast<int>(key.frame) - scroll == column)
                            touched.push_back(index);
                        index = static_cast<int>(key.next);
                    } while (index);
                }
            };
            recordGrouped(model->morphKeys, model->morphCount, model->morphTimelineRows, g_touchedMorph);
            recordGrouped(model->boneKeys, model->boneCount, model->boneTimelineRows, g_touchedBone);
        }
    }
    PanelPaint(&app);
    app.ClearTimelineRange();
    SelectionReeval(&app);
}

void UpdateTimelineDrag(MMDApp& app) {
    if (app.DraggingTimelineKeys())
        MoveSelectedKeys(app);
    else if (app.TimelineDragActive())
        UpdateSelectionBox(app);
}

void EndTimelineDrag(MMDApp& app) {
    if (!app.TimelineDragActive())
        return;
    app.ReleaseTimelineSelectionRecords();
    app.TimelineDragActive() = 0;
    app.DraggingTimelineKeys() = 0;
    g_snapshot = {};
    g_touchedDisplay.clear(); g_touchedMorph.clear(); g_touchedBone.clear();
    g_lastFirstCol = g_lastLastCol = g_lastFirstRow = g_lastLastRow = -1;
    PanelPaint(&app);
    app.ClearTimelineRange();
    RefreshFrameSelection(app);
}

} // namespace mikudancestudio
