#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "file_dialog.hpp"
#include "window_commands.hpp"
#include "outside_parent.hpp"
#include "mikudancestudio/dialog_resources.h"
#include "mikudancestudio/menu_commands.h"
#include <Windows.h>

#include <cstdint>
#include <new>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "../render/camera.hpp"
#include "mikudancestudio/accessory_layout.hpp"
#include "../model/global_key_track.hpp"
#include "../model/key_links.hpp"
#include "../model/model_references.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/view_preset_angles.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "edit_history.hpp"
#include "editor_state.hpp"
#include "frame_clipboard.hpp"
#include "interpolation_panel.hpp"
#include "../model/selected_keys.hpp"
#include "mikudancestudio/timeline_selection_grid.hpp"

namespace mikudancestudio {

template <typename Key, typename Reset> static void DeleteSelectedKeys(Key* keys, Reset reset) {
    if (!keys)
        return;

    // Each track has its own defaults and link rules for the permanent head.
    if (keys[0].selected) {
        keys[0].selected = 0;
        reset(keys[0], true);
    }
    for (std::size_t i = 1; i < mdl::kTimelineKeyCapacity; ++i) {
        auto& key = keys[i];
        if (!key.selected)
            continue;
        key.frame = 0;
        mdl::UnlinkKey(keys, key);
        key.selected = 0;
        reset(key, false);
        key.next = 0;
        key.previous = 0;
    }
}

static void ResetCameraRecord(mdl::CameraKey& key, bool head) {
    key.distance = -45.0f;
    key.eye[0] = 0.0f;
    key.eye[1] = head ? 10.0f : 0.0f;
    key.eye[2] = 0.0f;
    std::memset(key.target, 0, sizeof(key.target));
    key.parentModel = -1;
    key.parentBone = 0;
    mdl::ResetCameraInterpolation(key);
}

static void ResetLightRecord(mdl::LightKey& key, bool head) {
    if (head) {
        key.next = 0;
        key.direction[0] = -0.5f;
        key.direction[1] = -1.0f;
        key.direction[2] = 0.5f;
        key.color[0] = 0.602f;
        key.color[1] = 0.602f;
        key.color[2] = 0.602f;
    } else {
        std::memset(key.color, 0, sizeof(key.color));
        std::memset(key.direction, 0, sizeof(key.direction));
    }
}

static void ResetGravityRecord(mdl::GravityKey& key, bool head) {
    if (head)
        key.next = 0;
    key.noiseEnabled = 0;
    key.noise = 10;
    key.acceleration = 9.8f;
    key.direction[0] = 0.0f;
    key.direction[1] = -1.0f;
    key.direction[2] = 0.0f;
}

static void ResetAccessoryRecord(mdl::AccessoryKey& key, bool) {
    key.parentBone = 0;
    key.visible = 1;
    key.shadowEnabled = 0;
    key.parentModel = -1;
    std::memset(key.position, 0, sizeof(key.position));
    std::memset(key.rotation, 0, sizeof(key.rotation));
    key.opacity = 1.0f;
    key.scale = 1.0f;
}


// ---- global-track undo history (custom) ----------------------------------
// Camera-mode edits (camera/light/self-shadow/gravity/accessory keys) have
// no per-model undo ring, so they get their own history: each entry is a
// whole-track snapshot taken before the edit (the four global tracks are
// ~1.8 MB; accessory tracks are only copied when they hold keys, otherwise
// just the head record). Undo/redo swap the live tracks with the entry, so
// one snapshot serves both directions. Depth matches the model history.
namespace {

struct GlobalKeySnapshot {
    std::vector<mdl::CameraKey> cameras;
    std::vector<mdl::LightKey> lights;
    std::vector<mdl::SelfShadowKey> shadows;
    std::vector<mdl::GravityKey> gravity;
    std::vector<std::vector<mdl::AccessoryKey>> accessories;
    std::vector<mdl::AccessoryKey> accessoryHeads;
    std::int32_t frame = 0;
    std::uint32_t lastFrame = 0;
};

struct GlobalKeyHistory {
    std::vector<GlobalKeySnapshot> entries;
    int cursor = -1; // entry the next undo applies; -1 = nothing to undo
};

GlobalKeyHistory& GlobalHistory() {
    static GlobalKeyHistory history;
    return history;
}

template <class Key> std::vector<Key> CopyTrack(const Key* keys) {
    if (!keys)
        return {};
    return {keys, keys + mdl::kTimelineKeyCapacity};
}

template <class Key> void WriteTrack(Key* keys, const std::vector<Key>& saved) {
    if (keys && saved.size() == mdl::kTimelineKeyCapacity)
        std::memcpy(keys, saved.data(), saved.size() * sizeof(Key));
}

GlobalKeySnapshot CaptureGlobalKeys(MMDApp& app) {
    GlobalKeySnapshot snapshot;
    snapshot.cameras = CopyTrack(app.CameraKeys());
    snapshot.lights = CopyTrack(app.LightKeys());
    snapshot.shadows = CopyTrack(app.ShadowKeys());
    snapshot.gravity = CopyTrack(app.GravityKeys());
    snapshot.accessories.resize(mdl::kAccessorySlotCount);
    snapshot.accessoryHeads.resize(mdl::kAccessorySlotCount);
    for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot) {
        const auto* keys = app.AccessoryKeys(slot);
        if (!keys)
            continue;
        snapshot.accessoryHeads[slot] = keys[0];
        for (std::size_t i = 1; i < mdl::kTimelineKeyCapacity; ++i) {
            if (keys[i].frame != 0) {
                snapshot.accessories[slot] = CopyTrack(keys);
                break;
            }
        }
    }
    snapshot.frame = app.CurrentFrame();
    snapshot.lastFrame = app.LastRegisteredFrame();
    return snapshot;
}

void WriteGlobalKeys(MMDApp& app, const GlobalKeySnapshot& snapshot) {
    WriteTrack(app.CameraKeys(), snapshot.cameras);
    WriteTrack(app.LightKeys(), snapshot.lights);
    WriteTrack(app.ShadowKeys(), snapshot.shadows);
    WriteTrack(app.GravityKeys(), snapshot.gravity);
    for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot) {
        auto* keys = app.AccessoryKeys(slot);
        if (!keys)
            continue;
        if (!snapshot.accessories[slot].empty()) {
            WriteTrack(keys, snapshot.accessories[slot]);
        } else {
            // The track held no keys at snapshot time: restore the head
            // and return every other slot to the free pool.
            keys[0] = snapshot.accessoryHeads[slot];
            keys[0].next = 0;
            for (std::size_t i = 1; i < mdl::kTimelineKeyCapacity; ++i)
                keys[i] = mdl::AccessoryKey{};
        }
    }
    app.CurrentFrame() = snapshot.frame;
    app.LastRegisteredFrame() = snapshot.lastFrame;
}

bool AnyGlobalKeySelected(MMDApp& app) {
    const auto anySelected = [](const auto* keys) {
        if (!keys)
            return false;
        for (std::size_t i = 0; i < mdl::kTimelineKeyCapacity; ++i)
            if (keys[i].selected)
                return true;
        return false;
    };
    if (anySelected(app.CameraKeys()) || anySelected(app.LightKeys()) ||
        anySelected(app.ShadowKeys()) || anySelected(app.GravityKeys()))
        return true;
    for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot)
        if (anySelected(app.AccessoryKeys(slot)))
            return true;
    return false;
}

} // namespace

void editor::PushGlobalKeyUndo(MMDApp& app) {
    auto& history = GlobalHistory();
    history.entries.resize(static_cast<std::size_t>(history.cursor + 1));
    history.entries.push_back(CaptureGlobalKeys(app));
    if (history.entries.size() > static_cast<std::size_t>(mdl::kUndoHistoryDepth))
        history.entries.erase(history.entries.begin());
    history.cursor = static_cast<int>(history.entries.size()) - 1;
    editor::EnableUndo(app.MainWindow());
}

void editor::ClearGlobalKeyUndo() {
    GlobalHistory() = GlobalKeyHistory{};
}

namespace {

// Returns false when there is nothing to undo/redo.
bool ApplyGlobalHistory(MMDApp& app, bool redo) {
    auto& history = GlobalHistory();
    const int index = redo ? history.cursor + 1 : history.cursor;
    if (index < 0 || index >= static_cast<int>(history.entries.size()))
        return false;
    GlobalKeySnapshot current = CaptureGlobalKeys(app);
    WriteGlobalKeys(app, history.entries[static_cast<std::size_t>(index)]);
    history.entries[static_cast<std::size_t>(index)] = std::move(current);
    history.cursor = redo ? index : index - 1;
    return true;
}

} // namespace

static void DeleteGlobalKeyframes(MMDApp& app) {
    if (AnyGlobalKeySelected(app))
        editor::PushGlobalKeyUndo(app);
    DeleteSelectedKeys(app.CameraKeys(), ResetCameraRecord);
    DeleteSelectedKeys(app.LightKeys(), ResetLightRecord);
    DeleteSelectedKeys(app.ShadowKeys(), [&app](mdl::SelfShadowKey& key, bool head) {
        key.mode = app.Renderer()->standardEffectAvailable != 0;
        key.distance = 0.01125f;
        if (head)
            key.next = 0;
    });
    DeleteSelectedKeys(app.GravityKeys(), ResetGravityRecord);
    for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot)
        DeleteSelectedKeys(app.AccessoryKeys(slot), ResetAccessoryRecord);
}

void DeleteMarkedKeyframes(MMDApp* app) {
    if (!app)
        return;
    if (app->CameraMode())
        DeleteGlobalKeyframes(*app);
    else if (auto* model = app->SelectedModel())
        DeleteMarkedModelKeys(model, app->CurrentFrame());

    RefreshFrameSelection(*app);
    if (app->CameraMode())
        RefreshGlobalTracks(app);
    else if (auto* model = app->SelectedModel())
        SeekModelFrame(*model, app->CurrentFrame(), app->PlaybackPhysicsMode());
}

namespace {

struct FrameRange {
    std::uint32_t first = 0;
    std::uint32_t last = UINT32_MAX;

    bool Includes(std::uint32_t frame, bool head) const {
        return (head || frame != 0) && first <= frame && frame <= last;
    }
};

template <class Key> void SelectGlobalFrameRange(Key* keys, FrameRange range = {}) {
    if (!keys)
        return;
    for (std::size_t i = 0; i < mdl::kTimelineKeyCapacity; ++i)
        keys[i].selected = range.Includes(keys[i].frame, i == 0);
}

template <class Key>
void SelectModelFrameRange(Key* keys, std::size_t capacity, std::uint32_t roots,
                           FrameRange range = {}) {
    for (std::size_t i = 0; i < capacity; ++i)
        keys[i].allocated = range.Includes(keys[i].frame, i < roots);
}

} // namespace

void SelectFrameGroup(MMDApp* app, FrameGroup group) {
    auto* model = app->SelectedModel();
    if (!model)
        return;
    switch (group) {
    case FrameGroup::Bone:
        SelectModelFrameRange(model->boneKeys, mdl::kBoneKeyCapacity, model->boneCount);
        break;
    case FrameGroup::Display:
        SelectModelFrameRange(model->displayKeys, mdl::kDisplayKeyCapacity, 1);
        break;
    case FrameGroup::Morph:
        SelectModelFrameRange(model->morphKeys, mdl::kMorphKeyCapacity, model->morphCount);
        break;
    }
    RefreshFrameSelection(*app);
}

bool HandleFrameMenu(MMDApp& app, std::uint16_t id) {
    const auto editLine = [&app](LetterKey key, void (*edit)(MMDApp*)) {
        app.LetterKeyState(key) = 1;
        edit(&app);
        app.SceneModified() = 1;
    };
    switch (id) {
    case MDS_CMD_INSERT_BONE_CAMERA_FRAME_LINE:
        editLine(LetterKey::I, InsertBoneCameraFrameLine);
        return true;
    case MDS_CMD_DELETE_BONE_CAMERA_FRAME_LINE:
        editLine(LetterKey::K, DeleteBoneCameraFrameLine);
        return true;
    case MDS_CMD_INSERT_MORPH_LIGHT_FRAME_LINE:
        editLine(LetterKey::U, InsertFacialLightFrameLine);
        return true;
    case MDS_CMD_DELETE_MORPH_LIGHT_FRAME_LINE:
        editLine(LetterKey::J, DeleteFacialLightFrameLine);
        return true;
    case MDS_CMD_SELECT_ALL_BONE_FRAMES:
        SelectFrameGroup(&app, FrameGroup::Bone);
        return true;
    case MDS_CMD_SELECT_ALL_DISPLAY_FRAMES:
        SelectFrameGroup(&app, FrameGroup::Display);
        return true;
    case MDS_CMD_SELECT_ALL_MORPH_FRAMES:
        SelectFrameGroup(&app, FrameGroup::Morph);
        return true;
    case MDS_CMD_SELECT_ALL_CAMERA_FRAMES:
        app.LetterKeyState(LetterKey::C) = 1;
        SelectGlobalFrameRange(app.CameraKeys());
        RefreshFrameSelection(app);
        return true;
    case MDS_CMD_SELECT_ALL_LIGHT_FRAMES:
        app.LetterKeyState(LetterKey::L) = 1;
        SelectGlobalFrameRange(app.LightKeys());
        break;
    case MDS_CMD_SELECT_ALL_SELF_SHADOW_FRAMES:
        app.LetterKeyState(LetterKey::S) = 1;
        SelectGlobalFrameRange(app.ShadowKeys());
        break;
    case MDS_CMD_SELECT_ALL_GRAVITY_FRAMES:
        app.LetterKeyState(LetterKey::V) = 1;
        SelectGlobalFrameRange(app.GravityKeys());
        break;
    case MDS_CMD_SELECT_ALL_ACCESSORY_FRAMES:
        app.LetterKeyState(LetterKey::A) = 1;
        for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot)
            SelectGlobalFrameRange(app.AccessoryKeys(slot));
        break;
    default:
        return false;
    }
    PanelPaint(&app);
    return true;
}

// The range selector accepts both localized labels and track names.
static const char kJpAllFrame[] = "\x91\x53\xCC\xDA\xB0\xD1";                  // all frames
static const char kJpAllFacial[] = "\x91\x53\x95\x5C\x8F\xEE\xCC\xDA\xB0\xD1"; // all morph frames
static const char kJpAllBone[] =
    "\x91\x53\x83\x7B\x81\x5B\x83\x93\xCC\xDA\xB0\xD1";                // all bone frames
static const char kJpSelBone[] = "\x91\x49\x91\xF0\xCE\xDE\xB0\xDD";   // selected bones
static const char kJpSelFacial[] = "\x91\x49\x91\xF0\x95\x5C\x8F\xEE"; // selected morphs

// Column selection sync helpers. The original implementation searched
// every track from its head for every selected key (O(selected x tracks x
// track length)). Instead, collect the selected frames first, then walk
// each track chain once, marking keys whose frame was selected elsewhere.
// Only chain-reachable keys are marked, as with the head searches: a pool
// scan would also mark free slots (frame 0) and unlinked keys. Track
// chains are sorted with unique frames, which the head searches already
// assumed; the previous-frame check keeps duplicate-frame marking to the
// first key of the track, matching FindKeyAtOrAfter.
using FrameSet = std::unordered_set<std::uint32_t>;

template <class Key, class IsSelected>
static void CollectSelectedFrames(const Key* keys, std::size_t capacity, IsSelected isSelected,
                                  FrameSet& frames) {
    for (std::size_t i = 0; i < capacity; ++i) {
        if (isSelected(keys[i]))
            frames.insert(keys[i].frame);
    }
}

template <class Key, class ShouldMark, class Mark>
static void MarkTrackFrames(Key* keys, std::uint32_t head, std::size_t capacity,
                            ShouldMark shouldMark, Mark mark) {
    std::uint32_t index = head;
    std::uint32_t previousFrame = 0;
    bool havePrevious = false;
    // The step bound also terminates a corrupt cyclic chain, where the
    // head searches would loop forever.
    for (std::size_t steps = 0; steps < capacity; ++steps) {
        auto& key = keys[index];
        if ((!havePrevious || key.frame != previousFrame) && shouldMark(key.frame))
            mark(key);
        previousFrame = key.frame;
        havePrevious = true;
        if (!key.next || key.next >= capacity)
            break;
        index = key.next;
    }
}

// 0x530C10: "Delete model: %s.\nAll of the model's frame data will also be deleted.\n
//            All items attached to this model, including accessories, will also be changed.\n
//            (This operation cannot be undone.)\n\nAre you sure you want to delete it?"
static const char kMsgDelModelJp[] =
    "\x83\x82\x83\x66\x83\x8b\x81\x46"
    "%s"
    "\x82\xF0\x8D\xED\x8F\x9C\x82\xB5\x82\xDC\x82\xB7\n"
    "\x83\x82\x83\x66\x83\x8b\x82\xCC\x83\x74\x83\x8C\x81\x5B\x83\x80"
    "\x83\x66\x81\x5B\x83\x5E\x82\xE0\x91\x53\x82\xC4\x8D\xED\x8F\x9C"
    "\x82\xB3\x82\xEA\x82\xDC\x82\xB7\n"
    "\x82\xDC\x82\xBD\x83\x41\x83\x4E\x83\x5A\x83\x54\x83\x8A\x82\xC5"
    "\x82\xB1\x82\xCC\x83\x82\x83\x66\x83\x8B\x82\xC9\x92\xC7\x8F\x5D"
    "\x82\xB5\x82\xE9\x82\xE0\x82\xCC\x82\xCD\x92\x6E\x96\xCA\x82\xC9"
    "\x92\xC7\x8F\x5D\x82\xB5\x82\xE9\x82\xE6\x82\xA4\x82\xC9\x95\xCF"
    "\x8D\x58\x82\xB3\x82\xEA\x82\xDC\x82\xB7\n"
    "\x28\x82\xB1\x82\xCC\x91\x80\x8D\xEC\x82\xCD\x8C\xB3\x82\xC9"
    "\x96\xDF\x82\xB7\x8E\x96\x82\xCD\x82\xC5\x82\xAB\x82\xDC\x82\xB9"
    "\x82\xF1\x29\n\n"
    "\x8D\xED\x8F\x9C\x82\xB5\x82\xC4\x82\xE0\x82\xE6\x82\xEB\x82\xB5"
    "\x82\xA2\x82\xC5\x82\xB7\x82\xA9\x81\x48";
// 0x530C00: "Delete model"
static const char kCaptionDelModelJp[] = "\x83\x82\x83\x66\x83\x8b\x8d\xed\x8f\x9c";
// 0x530CF0: EN delete-model message.
static const char kMsgDelModelEn[] = "Trying to delete Model(%s). \n"
                                     "All flame data about this model will be deleted too.\n"
                                     "(This operation cannot undo!!)\n\nAre you OK?";

// ---------------------------------------------------------------------------
// Editor actions preserve command notification and refresh order.
// ---------------------------------------------------------------------------

void editor::ApplyHistory(MMDApp& app, HWND window, int command, HistorySource source) {
    if (app.CameraMode()) {
        const bool redo = command == panel::kRedoButton;
        if (!ApplyGlobalHistory(app, redo))
            return;
        app.SceneModified() = 1;
        const auto& history = GlobalHistory();
        EnableWindow(GetDlgItem(window, panel::kUndoButton), history.cursor >= 0);
        EnableWindow(GetDlgItem(window, panel::kRedoButton),
                     history.cursor + 1 < static_cast<int>(history.entries.size()));
        RefreshFrameSelection(app);
        RefreshGlobalTracks(&app);
        if (auto* model = app.SelectedModel())
            SeekModelFrame(*model, app.CurrentFrame(), app.PlaybackPhysicsMode());
        PanelPaint(&app);
        if (source == HistorySource::Button)
            SetFocus(window);
        return;
    }
    auto* model = app.SelectedModel();
    if (!model)
        return;

    const bool redo = command == panel::kRedoButton;
    auto& available = redo ? model->redoDirty : model->undoDirty;
    auto& opposite = redo ? model->undoDirty : model->redoDirty;
    if (source == HistorySource::Shortcut && !available)
        return;
    if (source == HistorySource::Button)
        app.SceneModified() = 1;

    if (redo)
        RedoModelEdit(model, app.CurrentFrame());
    else
        UndoModelEdit(model, app.CurrentFrame());

    const auto cursor = model->UndoCursor();
    const auto operation = model->undoRings[0].slots[cursor].operation;
    if (cursor == model->LatestUndoCursor() || (!redo && operation == mdl::UndoOperation::Empty)) {
        EnableWindow(GetDlgItem(window, command), FALSE);
        available = 0;
        if (source == HistorySource::Button)
            SetFocus(window);
    }
    EnableWindow(GetDlgItem(window, redo ? panel::kUndoButton : panel::kRedoButton), TRUE);
    opposite = 1;
    RefreshFrameSelection(app);
    // Morph values / IK / visibility may have been restored with the keys.
    SyncModelEditControls(model);
    if (redo && operation != mdl::UndoOperation::BonePose)
        SeekModelFrame(*model, app.CurrentFrame(), app.PlaybackPhysicsMode());
    if (source == HistorySource::Button) {
        SetFocus(window);
        app.PhysicsResetPending() = 1;
    }
}

static void SelectModelRange(mdl::ModelRecord& model, const char* scope, FrameRange range) {
    const auto matches = [scope](const char* jp, const char* en) {
        return std::strcmp(scope, jp) == 0 || std::strcmp(scope, en) == 0;
    };
    const bool all = matches(kJpAllFrame, "All frame");
    const bool bones = all || matches(kJpAllBone, "All bone");
    const bool morphs = all || matches(kJpAllFacial, "All facial");
    if (bones || morphs) {
        if (bones)
            SelectModelFrameRange(model.boneKeys, mdl::kBoneKeyCapacity, model.boneCount, range);
        if (morphs && model.morphCount)
            SelectModelFrameRange(model.morphKeys, mdl::kMorphKeyCapacity, model.morphCount, range);
        if (all)
            SelectModelFrameRange(model.displayKeys, mdl::kDisplayKeyCapacity, 1, range);
    } else if (matches(kJpSelBone, "Sel Bone")) {
        for (std::uint32_t i = 0; i < model.boneCount; ++i) {
            if (model.boneSelection[i])
                MarkKeyTrackRangeByName(&model, range.first, range.last, model.boneTable[i].name);
        }
    } else if (matches(kJpSelFacial, "Sel facial")) {
        for (std::uint32_t i = 0; i < model.facialFrameCount; ++i) {
            const auto& group = model.displayFrames[i];
            if (group.selected)
                MarkKeyTrackRangeByName(&model, range.first, range.last, group.name);
        }
    } else {
        MarkKeyTrackRangeByName(&model, range.first, range.last, scope);
    }
}

static void SelectGlobalRange(MMDApp& app, int scope, FrameRange range) {
    switch (scope) {
    case 0:
        SelectGlobalFrameRange(app.CameraKeys(), range);
        break;
    case 1:
        SelectGlobalFrameRange(app.LightKeys(), range);
        break;
    case 2:
        SelectGlobalFrameRange(app.ShadowKeys(), range);
        break;
    case 3:
        SelectGlobalFrameRange(app.GravityKeys(), range);
        break;
    default:
        for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot) {
            const auto* accessory = app.AccessorySlot(slot);
            if (accessory && accessory->order == scope - 4) {
                SelectGlobalFrameRange(app.AccessoryKeys(slot), range);
                break;
            }
        }
    }
}

static void SelectKeyframesInRange(MMDApp* app, HWND hwnd) {
    char text[20]{};
    GetDlgItemTextA(hwnd, panel::kRangeStartEdit, text, 8);
    const auto from = static_cast<std::uint32_t>(std::atol(text));
    GetDlgItemTextA(hwnd, panel::kRangeStopEdit, text, 8);
    const auto to = static_cast<std::uint32_t>(std::atol(text));
    GetDlgItemTextA(hwnd, panel::kRegisterScopeCombo, text, sizeof text);
    if (app->CameraMode()) {
        const auto scope =
            SendDlgItemMessageA(hwnd, panel::kRegisterScopeCombo, CB_GETCURSEL, 0, 0);
        SelectGlobalRange(*app, static_cast<int>(scope), {from, to});
    } else if (auto* model = app->SelectedModel()) {
        SelectModelRange(*model, text, {from, to});
    }
    RefreshFrameSelection(*app);
    SetFocus(hwnd);
}

static void SyncModelSelection(mdl::ModelRecord& model) {
    // Bone/morph selections extend to bone, morph and display tracks;
    // display selections extend only to bone and morph tracks (the
    // original includeDisplay=false for the display pass). Keep the two
    // frame sets separate to preserve that asymmetry.
    const auto allocated = [](const auto& key) { return key.allocated != 0; };
    FrameSet boneMorphFrames;
    CollectSelectedFrames(model.boneKeys, mdl::kBoneKeyCapacity, allocated, boneMorphFrames);
    CollectSelectedFrames(model.morphKeys, mdl::kMorphKeyCapacity, allocated, boneMorphFrames);
    FrameSet anyFrames = boneMorphFrames;
    CollectSelectedFrames(model.displayKeys, mdl::kDisplayKeyCapacity, allocated, anyFrames);
    if (anyFrames.empty())
        return;

    const auto inAny = [&anyFrames](std::uint32_t frame) {
        return anyFrames.find(frame) != anyFrames.end();
    };
    const auto inBoneMorph = [&boneMorphFrames](std::uint32_t frame) {
        return boneMorphFrames.find(frame) != boneMorphFrames.end();
    };
    const auto mark = [](auto& key) { key.allocated = 1; };
    for (std::uint32_t i = 0; i < model.boneCount; ++i)
        MarkTrackFrames(model.boneKeys, i, mdl::kBoneKeyCapacity, inAny, mark);
    for (std::uint32_t i = 0; i < model.morphCount; ++i)
        MarkTrackFrames(model.morphKeys, i, mdl::kMorphKeyCapacity, inAny, mark);
    MarkTrackFrames(model.displayKeys, 0, mdl::kDisplayKeyCapacity, inBoneMorph, mark);
}

static void SyncGlobalSelection(MMDApp& app) {
    // A selected key extends to every other track, not its own. Record,
    // per frame, how many track families selected it and (if only one)
    // which, so each track is marked exactly when another family
    // selected that frame. Families: camera, light, self-shadow,
    // gravity, then one per existing accessory slot.
    const auto selected = [](const auto& key) { return key.selected != 0; };
    std::vector<FrameSet> familyFrames;
    const auto collect = [&familyFrames, &selected](const auto* keys) {
        FrameSet frames;
        CollectSelectedFrames(keys, mdl::kTimelineKeyCapacity, selected, frames);
        familyFrames.push_back(std::move(frames));
    };
    collect(app.CameraKeys());
    collect(app.LightKeys());
    collect(app.ShadowKeys());
    collect(app.GravityKeys());
    std::vector<int> accessorySlots;
    for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot) {
        if (!app.AccessorySlot(slot))
            continue;
        accessorySlots.push_back(slot);
        collect(app.AccessoryKeys(slot));
    }

    struct FrameSources {
        int families = 0;
        int onlyFamily = -1;
    };
    std::unordered_map<std::uint32_t, FrameSources> sources;
    for (std::size_t family = 0; family < familyFrames.size(); ++family) {
        for (const auto frame : familyFrames[family]) {
            auto& entry = sources[frame];
            ++entry.families;
            entry.onlyFamily = static_cast<int>(family);
        }
    }
    if (sources.empty())
        return;

    const auto mark = [](auto& key) { key.selected = 1; };
    const auto markTrack = [&sources, &mark](auto* keys, int family) {
        MarkTrackFrames(
            keys, 0, mdl::kTimelineKeyCapacity,
            [&sources, family](std::uint32_t frame) {
                const auto it = sources.find(frame);
                return it != sources.end() &&
                       (it->second.families > 1 || it->second.onlyFamily != family);
            },
            mark);
    };
    markTrack(app.CameraKeys(), 0);
    markTrack(app.LightKeys(), 1);
    markTrack(app.ShadowKeys(), 2);
    markTrack(app.GravityKeys(), 3);
    for (std::size_t i = 0; i < accessorySlots.size(); ++i)
        markTrack(app.AccessoryKeys(accessorySlots[i]), static_cast<int>(i) + 4);
}

static void SyncKeyframeSelection(MMDApp* app) {
    if (app->CameraMode())
        SyncGlobalSelection(*app);
    else if (auto* model = app->SelectedModel())
        SyncModelSelection(*model);
    RefreshFrameSelection(*app);
}
static void DeleteSelectedModel(MMDApp* app, HWND hwnd) {
    if (app->EnglishNameDialog())
        return;
    const auto row = SendDlgItemMessageA(hwnd, panel::kMainComboModel, CB_GETCURSEL, 0, 0);
    app->state.enterKeyState = 1;
    const int slot = editor::FindModelSlotByComboId(*app, static_cast<int>(row));
    if (slot < 0)
        return;
    const auto& model = *app->ModelSlot(slot);
    char text[256];
    if (app->EnglishUI())
        sprintf_s(text, kMsgDelModelEn, model.nameEn);
    else
        sprintf_s(text, kMsgDelModelJp, model.name);
    const UINT flags = MB_OKCANCEL | (app->FloatingWindow() ? MB_TOPMOST : 0);
    if (MessageBoxA(hwnd, text, kCaptionDelModelJp, flags) != IDOK)
        return;
    if (app->FrameCopyOrPhysicsDialog()) {
        SeekSelectedModelToCurrentFrame(app);
        DestroyWindow(app->FrameCopyOrPhysicsDialog());
        app->FrameCopyOrPhysicsDialog() = nullptr;
        EnableWindow(GetDlgItem(hwnd, panel::kMainComboModel), TRUE);
        EnableWindow(GetDlgItem(hwnd, panel::kPlayButton), TRUE);
    }
    const RemovedModel removed{slot, model.comboSelIndex, model.comboSelIndex2};
    ClearModelSlot(app->ModelSlot(slot));
    app->SceneModified() = 1;
    app->state.mainModelComboSelection = 0;
    for (const auto* remaining : app->state.modelSlots) {
        if (remaining) {
            app->state.mainModelComboSelection = 1;
            break;
        }
    }

    for (int id : {panel::kMainComboModel, panel::kMainComboGround, panel::kMainComboNormal})
        SendDlgItemMessageA(hwnd, id, CB_DELETESTRING, row, 0);
    SendDlgItemMessageA(hwnd, panel::kMainComboModel, CB_SETCURSEL, 0, 0);
    const auto count = SendDlgItemMessageA(hwnd, panel::kAccessoryCombo, CB_GETCOUNT, 0, 0);
    for (int index = 0; index < count; ++index) {
        char label[256];
        SendDlgItemMessageA(hwnd, panel::kAccessoryCombo, CB_GETLBTEXT, index,
                            reinterpret_cast<LPARAM>(label));
        SendDlgItemMessageA(hwnd, panel::kRegisterScopeCombo, CB_ADDSTRING, 0,
                            reinterpret_cast<LPARAM>(label));
    }
    RemoveModelReferences(*app, removed);
    ApplyModelComboSelection(app);
}

static void EditOutsideParent(MMDApp* app, HWND hwnd) {
    if (!app->SelectedModel())
        return;
    OutsideParentDialog editor(*app);
    app->state.enterKeyState = 1;
    app->state.accessoryEditDialogOpen = 1;
    const int resource = app->state.englishUI ? MDS_DLG_OUTSIDE_PARENT_EN : MDS_DLG_OUTSIDE_PARENT_JP;
    const auto result = DialogBoxParamA(static_cast<HINSTANCE>(app->HInstance()),
                                        MAKEINTRESOURCEA(resource), hwnd,
                                        OutsideParentDialog::DialogProc,
                                        reinterpret_cast<LPARAM>(&editor));
    app->state.accessoryEditDialogOpen = 0;
    if (result == IDCANCEL)
        return;
    app->SceneModified() = 1;
    if (!editor.Registered())
        return;
    SeekModelFrame(*app->SelectedModel(), app->CurrentFrame(), app->PlaybackPhysicsMode());
    RebuildTimelineTrackPanel(app);
    SelectionReeval(app);
}

bool HandleFrameEditControl(MMDApp* app, HWND hwnd, std::uint16_t id) {
    switch (id) {
    case panel::kUndoButton:
    case panel::kRedoButton:
        editor::ApplyHistory(*app, hwnd, id, editor::HistorySource::Button);
        break;

    case panel::kViewFrontButton:
    case panel::kViewBackButton:
    case panel::kViewTopButton:
    case panel::kViewLeftButton:
    case panel::kViewRightButton:
    case panel::kViewBottomButton: {
        static constexpr ViewPreset views[] = {
            ViewPreset::Front, ViewPreset::Back, ViewPreset::Top,
            ViewPreset::Left, ViewPreset::Right, ViewPreset::Bottom,
        };
        ApplyViewPreset(*app, views[id - panel::kViewFrontButton]);
        PostViewRefresh(app);
        SelectTimelineTrack(GlobalTimelineTrack::Camera);
        break;
    }

    case panel::kPlayButton:
        editor::TogglePlayback(*app);
        break;

    // ------------------------------------------------------------------
    // 411/413/414 (0x0047FAE5 / 0x0047FAFA / 0x0047FB0F): toggle bytes
    // 0x341 / 0x342 / 0x9ED99 (setz cl / al / cl; mov [..], cl).
    // ------------------------------------------------------------------
    case panel::kPlaybackLoopCheckbox:
        app->PlaybackLoopEnabled() = app->PlaybackLoopEnabled() == 0 ? 1 : 0;
        break;
    case panel::kPlaybackReturnCheckbox:
        app->state.moveToPlaybackCursorOnStop =
            app->state.moveToPlaybackCursorOnStop == 0 ? 1 : 0;
        break;
    case panel::kPlaybackFromCurrentCheckbox:
        app->PlaybackStartsAtCurrentFrame() = app->PlaybackStartsAtCurrentFrame() == 0 ? 1 : 0;
        break;

    case panel::kCameraRefModelCheckbox:
        ChangeCameraReference(*app, id);
        break;

    // ------------------------------------------------------------------
    // 418/419 (0x00480734 / 0x0048072A): single refresh helpers.
    // ------------------------------------------------------------------
    case panel::kPreviousFrameButton:
        StepFrame(app, false);
        break;
    case panel::kNextFrameButton:
        StepFrame(app, true);
        break;

    // ------------------------------------------------------------------
    // 429 (0x004862E0): frame-scroll gate.  count = (sidebar - 0x54) / 26
    // (magic 0x4EC4EC4F, sar 3); dword 0x97C = frame(0x980) - count when
    // positive else 0; PanelPaint; when byte 0xA06CC != 0:
    // 0x4C2A00(0xCC sub, x = 0x97C, ho = sidebar) + InvalidateRect of
    // {6, 0x5F, sidebar-3, 0x92}.
    // ------------------------------------------------------------------
    case panel::kShowCurrentFrameButton: {
        const std::int32_t sidebar = app->SidebarWidth();
        const std::int32_t count = (sidebar - 0x54) / 26;
        const std::int32_t frame = app->state.currentFrame;
        if (frame > count) {
            app->state.timelineStartFrame = frame - count;
        } else {
            app->state.timelineStartFrame = 0;
        }
        PanelPaint(app);
        if (app->state.waveEnabled != 0) {
            TimelineDrawTicks(app->state.timelineStartFrame, sidebar);
            RECT rc;
            rc.left = 6;
            rc.top = 0x5F + TimelineOriginY();
            rc.right = sidebar - 3;
            rc.bottom = 0x92 + TimelineOriginY();
            InvalidateRect(hwnd, &rc, FALSE);
        }
        break;
    }

    case panel::kCurveCopyButton:
        CopyInterpolationCurve(*app);
        break;

    case panel::kCurvePasteButton:
        ApplyInterpolationCurve(*app, CurveSource::Clipboard);
        break;

    case panel::kCurveLinearButton:
        ApplyInterpolationCurve(*app, CurveSource::Linear);
        break;

    case panel::kLoadModelButton:
        files::Open(*app, files::Type::Model);
        SelectTimelineTrack(GlobalTimelineTrack::Camera);
        break;

    case panel::kDeleteModelButton: // delete model (0x0047FCF5) -> DeleteSelectedModel
        DeleteSelectedModel(app, hwnd);
        break;

    case panel::kRegisterModelDisplayButton: {
        app->SceneModified() = 1;
        mdl::ModelRecord* model = app->SelectedModel();
        BeginModelKeyUndo(*model, app->state.currentFrame, 0, false, true);
        mdl::ClearModelKeySelection(*model);
        RegisterDisplayKeyCurrent(model, app->state.currentFrame);
        if (app->LastRegisteredFrame() < model->maxFrame)
            app->LastRegisteredFrame() = model->maxFrame;
        PanelPaint(app);
        break;
    }

    // ------------------------------------------------------------------
    // 439 (0x0047F3AF): checkbox 0x1B7 -> model byte 0x2D8D (1/0).
    // ------------------------------------------------------------------
    case panel::kModelVisibleCheckbox: {
        app->SelectedModel()->loadComplete =
            IsDlgButtonChecked(hwnd, panel::kModelVisibleCheckbox) == 1 ? 1 : 0;
        break;
    }

    // ------------------------------------------------------------------
    // 440/441 (0x0048A166 / 0x0048A133): model-flag toggles 0x37C0 /
    // 0x31BE when the active model exists; the original then jumps into
    // def_47E903, a no-op for these ids.
    // ------------------------------------------------------------------
    case panel::kShadowCheckbox: {
        mdl::ModelRecord* model = app->SelectedModel();
        if (model != nullptr) {
            mdl::ModelRecord& record = *model;
            record.shadowEnabled = record.shadowEnabled == 0 ? 1 : 0;
        }
        break;
    }
    case panel::kAddBlendCheckbox: {
        mdl::ModelRecord* model = app->SelectedModel();
        if (model != nullptr) {
            mdl::ModelRecord& record = *model;
            record.additiveBlend = record.additiveBlend == 0 ? 1 : 0;
        }
        break;
    }

    // ------------------------------------------------------------------
    // 444/445 (0x0047F319 / 0x0047F364): combo 0x1BB selection writes the
    // flag byte +0x12 of the 24-byte-stride table model+0x26C0 (1 / 0).
    // ------------------------------------------------------------------
    case panel::kIkOnRadio: {
        const LRESULT sel =
            SendMessageA(GetDlgItem(hwnd, panel::kIkChainCombo), CB_GETCURSEL, 0, 0);
        mdl::ModelRecord* model = app->SelectedModel();
        mdl::IkChain* chains = model->ikChains;
        if (chains != nullptr) {
            chains[sel].enabled = 1;
        }
        break;
    }
    case panel::kIkOffRadio: {
        const LRESULT sel =
            SendMessageA(GetDlgItem(hwnd, panel::kIkChainCombo), CB_GETCURSEL, 0, 0);
        mdl::ModelRecord* model = app->SelectedModel();
        mdl::IkChain* chains = model->ikChains;
        if (chains != nullptr) {
            chains[sel].enabled = 0;
        }
        break;
    }

    case panel::kPerspectiveCheckbox: {
        app->CameraPerspective() = !app->CameraPerspective();
        if (!app->CameraPerspective())
            ApplyCameraProjection(*app);
        SelectTimelineTrack(GlobalTimelineTrack::Camera);
        break;
    }

    // ------------------------------------------------------------------
    // 423 (0x004810F8): DeleteMarkedKeyframes(app) then dirty 0xA0B0D.
    // ------------------------------------------------------------------
    case panel::kDeleteFramesButton:
        DeleteMarkedKeyframes(app);
        app->SceneModified() = 1;
        break;

    case panel::kEditExternalParentButton:
        EditOutsideParent(app, hwnd);
        break;

    case panel::kSelectRangeButton: // frame-range selection (0x004829E4) -> SelectKeyframesInRange
        SelectKeyframesInRange(app, hwnd);
        break;

    case panel::kSelectColumnButton: // selection-mark sync (0x0048073E) -> SyncKeyframeSelection
        SyncKeyframeSelection(app);
        break;

    case panel::kCopyFramesButton: // frame copy (0x004834D2) -> CopySelectedKeyframes
        CopySelectedKeyframes(app, hwnd);
        break;

    case panel::kPasteButton: // frame paste (0x00484973) -> PasteSelectedKeyframes
        PasteSelectedKeyframes(app, hwnd);
        break;

    case panel::kReversePasteButton: // reverse paste (0x00485CF2) -> PasteMirroredBoneKeyframes
        PasteMirroredBoneKeyframes(app, hwnd);
        break;

    // ------------------------------------------------------------------
    // 424 (0x00488300): frame-edit dialog.  0x2F8 == 0 only; dirty
    // 0xBC, then DialogBoxParamA with the locale-gated template (0x25E
    // when byte 0xA0B4C == 0 i.e. JP UI, 0x28C otherwise) and the
    // sub_44C5D0 dialog proc.
    // ------------------------------------------------------------------
    case panel::kExpandShrinkButton: {
        if (app->CameraMode() != 0) {
            break;
        }
        app->state.enterKeyState = 1;
        if (app->state.englishUI != 0) {
            DialogBoxParamA(static_cast<HINSTANCE>(app->HInstance()),
                            MAKEINTRESOURCEA(MDS_DLG_FRAME_SCALE_EN), hwnd, &FrameRangeDlgProc, 0);
        } else {
            DialogBoxParamA(static_cast<HINSTANCE>(app->HInstance()),
                            MAKEINTRESOURCEA(MDS_DLG_FRAME_SCALE_JP), hwnd, &FrameRangeDlgProc, 0);
        }
        break;
    }

    default:
        return false;
    }
    return true;
}

} // namespace mikudancestudio
