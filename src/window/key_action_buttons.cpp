// Central-right key-action buttons. See key_action_buttons.hpp.
//
// Semantics, following the existing commands where they exist:
//  * 全キー選択 mirrors the 編集 menu select-all commands (pool scan:
//    track heads plus every key with a non-zero frame), applied to all
//    bone/morph/display tracks of the selected model, or to every
//    global track (camera/light/self-shadow/gravity/accessories) in
//    camera mode.
//  * 対象全キー selects every key on the currently selected bone tracks
//    (boneSelection) and morph tracks (displayFrames rows) only.
//  * 物理解除 registers, at the current frame, a zero pose key with the
//    physics flag OFF for each selected bone that has a rigid body.
//    The physics flag lives in the bone key (BoneKey::physicsDisabled),
//    not in the display/IK/external-parent key, so no display key is
//    registered. Undoable through the normal bone-key undo snapshot,
//    which is taken before the pose is zeroed.
//  * 対象へペースト remaps the frame clipboard onto the selected
//    bone/morph target tracks at the current frame, preserving frame
//    offsets and bone interpolation exactly as the normal paste does
//    (RegisterBoneKeyAt / RegisterMorphKeyAt). Bone keys only go to
//    bone tracks and morph keys only to morph tracks; a clipboard kind
//    with no matching target kind rejects the whole paste instead of
//    pasting partially. Display keys in the clipboard are ignored, as
//    in the existing selected-target paste. Bone pastes are undoable
//    (BeginBoneKeyInsertionUndo), morph pastes are not, matching the
//    existing paste.
//  * 外部親1 records the selected bone as the external-parent child;
//    外部親2 makes the then-selected bone its external parent. Only
//    bones with an external-parent binding slot (move / IK bones, the
//    ones the 外部親設定 dialog lists) can be the child, and the parent
//    must be a bone the dialog offers (type < InertTip or FixedAxis).
//    Same-model and cross-model parents are both allowed, as in MMD.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "key_action_buttons.hpp"

#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "edit_history.hpp"
#include "window_commands.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "../model/selected_keys.hpp"

namespace mikudancestudio {
namespace {

bool English(const MMDApp& app) {
    return app.EnglishUI() != 0;
}

void Message(MMDApp& app, const wchar_t* jp, const wchar_t* en, const wchar_t* title) {
    MessageBoxW(app.MainWindow(), English(app) ? en : jp, title, MB_OK | MB_TOPMOST);
}

// Model/bone names are stored in CP932 (nameEn is ASCII).
std::wstring WideName(const char* text, std::size_t capacity) {
    std::size_t length = 0;
    while (length < capacity && text[length] != '\0')
        ++length;
    if (length == 0)
        return {};
    const int size = MultiByteToWideChar(932, 0, text, static_cast<int>(length), nullptr, 0);
    if (size <= 0)
        return {};
    std::wstring wide(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(932, 0, text, static_cast<int>(length), wide.data(), size);
    return wide;
}

std::wstring ModelName(const mdl::ModelRecord& model, bool english) {
    std::wstring name = WideName(english ? model.nameEn : model.name, sizeof(model.name));
    if (name.empty())
        name = WideName(model.name, sizeof(model.name));
    return name;
}

std::wstring BoneName(const mdl::BoneRecord& bone, bool english) {
    std::wstring name = WideName(english ? bone.nameEn : bone.name, sizeof(bone.name));
    if (name.empty())
        name = WideName(bone.name, sizeof(bone.name));
    return name;
}

mdl::ModelRecord* RequireModel(MMDApp& app, const wchar_t* title) {
    if (app.CameraMode()) {
        Message(app, L"カメラモードでは使えません。モデルモードで実行してください。",
                L"Not available in camera mode. Switch to model mode first.", title);
        return nullptr;
    }
    auto* model = app.SelectedModel();
    if (!model)
        Message(app, L"モデルが選択されていません。", L"No model is selected.", title);
    return model;
}

// Selected bone tracks (boneSelection). Deliberately not selectedBone:
// it can lag behind a morph-track selection, which would pull an
// unselected bone track into 対象全キー / 対象へペースト / 物理解除.
std::vector<int> SelectedBones(const mdl::ModelRecord& model) {
    std::vector<int> bones;
    if (model.boneSelection) {
        for (std::uint32_t i = 0; i < model.boneCount; ++i)
            if (model.boneSelection[i])
                bones.push_back(static_cast<int>(i));
    }
    return bones;
}

std::vector<int> SelectedMorphs(const mdl::ModelRecord& model) {
    std::vector<int> morphs;
    if (!model.displayFrames)
        return morphs;
    for (int i = 0; i < model.facialFrameCount; ++i) {
        const auto& row = model.displayFrames[i];
        if (row.selected && row.targetIndex < model.morphCount &&
            std::find(morphs.begin(), morphs.end(), static_cast<int>(row.targetIndex)) ==
                morphs.end())
            morphs.push_back(row.targetIndex);
    }
    return morphs;
}

template <class Key> void MarkTrack(Key* keys, std::uint32_t root, std::size_t capacity) {
    if (!keys || root >= capacity)
        return;
    std::uint32_t index = root;
    for (std::size_t steps = 0; steps < capacity; ++steps) {
        keys[index].allocated = 1;
        const std::uint32_t next = keys[index].next;
        if (next == 0 || next >= capacity)
            break;
        index = next;
    }
}

template <class Key>
void SelectAllModelKeys(Key* keys, std::size_t capacity, std::uint32_t roots) {
    if (!keys)
        return;
    for (std::size_t i = 0; i < capacity; ++i)
        keys[i].allocated = (i < roots || keys[i].frame != 0) ? 1 : 0;
}

template <class Key> void SelectAllGlobalKeys(Key* keys) {
    if (!keys)
        return;
    for (std::size_t i = 0; i < mdl::kTimelineKeyCapacity; ++i)
        keys[i].selected = (i == 0 || keys[i].frame != 0) ? 1 : 0;
}

void SelectAllKeys(MMDApp& app) {
    if (app.CameraMode()) {
        SelectAllGlobalKeys(app.CameraKeys());
        SelectAllGlobalKeys(app.LightKeys());
        SelectAllGlobalKeys(app.ShadowKeys());
        SelectAllGlobalKeys(app.GravityKeys());
        for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot)
            SelectAllGlobalKeys(app.AccessoryKeys(slot));
    } else {
        auto* model = RequireModel(app, L"全キー選択");
        if (!model)
            return;
        SelectAllModelKeys(model->boneKeys, mdl::kBoneKeyCapacity, model->boneCount);
        SelectAllModelKeys(model->morphKeys, mdl::kMorphKeyCapacity, model->morphCount);
        SelectAllModelKeys(model->displayKeys, mdl::kDisplayKeyCapacity, 1);
    }
    RefreshFrameSelection(app);
}

void SelectTargetTrackKeys(MMDApp& app) {
    auto* model = RequireModel(app, L"対象全キー");
    if (!model)
        return;
    const auto bones = SelectedBones(*model);
    const auto morphs = SelectedMorphs(*model);
    if (bones.empty() && morphs.empty()) {
        Message(app,
                L"対象のトラック（ボーン／モーフ）が選択されていません。"
                L"タイムラインでトラック名を選択してください。",
                L"No bone/morph track is selected. Select a track name in the timeline first.",
                L"対象全キー");
        return;
    }
    mdl::ClearModelKeySelection(*model);
    for (const int bone : bones)
        MarkTrack(model->boneKeys, static_cast<std::uint32_t>(bone), mdl::kBoneKeyCapacity);
    for (const int morph : morphs)
        MarkTrack(model->morphKeys, static_cast<std::uint32_t>(morph), mdl::kMorphKeyCapacity);
    RefreshFrameSelection(app);
}

// Slot of the key at `frame` on the track rooted at `root`, or -1.
template <class Key>
int FindKeySlot(const Key* keys, std::uint32_t root, std::size_t capacity, std::uint32_t frame) {
    if (!keys || root >= capacity)
        return -1;
    std::uint32_t index = root;
    for (std::size_t steps = 0; steps < capacity; ++steps) {
        if (keys[index].frame == frame)
            return static_cast<int>(index);
        const std::uint32_t next = keys[index].next;
        if (next == 0 || next >= capacity || keys[next].frame > frame)
            return -1;
        index = next;
    }
    return -1;
}

void ReleasePhysics(MMDApp& app) {
    auto* model = RequireModel(app, L"物理解除");
    if (!model)
        return;
    std::vector<int> targets;
    for (const int bone : SelectedBones(*model))
        if (model->boneTable[bone].hasRigidBody)
            targets.push_back(bone);
    if (targets.empty()) {
        Message(app,
                L"物理ボーンが選択されていません。"
                L"剛体のあるボーンを選択してください。",
                L"No physics bone is selected. Select a bone that has a rigid body.",
                L"物理解除");
        return;
    }
    const int frame = app.CurrentFrame();
    const bool autoInterpolation =
        SendMessageA(GetDlgItem(app.MainWindow(), panel::kAutoInterpolationCheckbox), BM_GETCHECK,
                     0, 0) == BST_CHECKED;

    // Undo snapshot first: it captures the current pose of every bone,
    // so Ctrl+Z restores both the keys and the pre-release pose.
    BeginModelKeyUndo(*model, frame, targets.size(), false, false);
    mdl::ClearModelKeySelection(*model);
    ResetBoneKeyCursor(model);

    std::vector<int> registered;
    for (const int bone : targets) {
        mdl::BoneClipboardRecord record{};
        std::strncpy(record.name, model->boneTable[bone].name, sizeof(record.name) - 1);
        record.frame = 0;
        record.rotation[3] = 1.0f;
        record.physicsDisabled = 1;
        // Keep the interpolation of a key already at this frame;
        // otherwise linear, as a freshly inserted key gets.
        const int existing = FindKeySlot(model->boneKeys, static_cast<std::uint32_t>(bone),
                                         mdl::kBoneKeyCapacity, static_cast<std::uint32_t>(frame));
        if (existing >= 0) {
            std::memcpy(record.interpolation, model->boneKeys[existing].interpolation,
                        sizeof(record.interpolation));
        } else {
            for (int lane = 0; lane < 4; ++lane) {
                record.interpolation[lane] = 20;
                record.interpolation[4 + lane] = 20;
                record.interpolation[8 + lane] = 107;
                record.interpolation[12 + lane] = 107;
            }
        }
        if (!RegisterBoneKeyAt(model, record, frame, bone))
            break;
        registered.push_back(bone);
        // StoreBoneKey only copies the position for some bone types;
        // force the registered key to the zero pose either way.
        const int slot = FindKeySlot(model->boneKeys, static_cast<std::uint32_t>(bone),
                                     mdl::kBoneKeyCapacity, static_cast<std::uint32_t>(frame));
        if (slot >= 0) {
            auto& key = model->boneKeys[slot];
            key.position[0] = key.position[1] = key.position[2] = 0.0f;
            key.rotation[0] = key.rotation[1] = key.rotation[2] = 0.0f;
            key.rotation[3] = 1.0f;
            key.physicsDisabled = 1;
            key.allocated = 1;
            if (autoInterpolation)
                for (int lane = 0; lane < 4; ++lane)
                    RebuildBoneKeyInterpolation(model, slot, lane);
        }
    }

    for (const int bone : registered) {
        auto& record = model->boneTable[bone];
        const bool wasEnabled = record.physicsDisabled == 0;
        record.trans[0] = record.trans[1] = record.trans[2] = 0.0f;
        record.rotQuat[0] = record.rotQuat[1] = record.rotQuat[2] = 0.0f;
        record.rotQuat[3] = 1.0f;
        record.physicsDisabled = 1;
        if (wasEnabled && app.PlaybackPhysicsMode() >= 2)
            NotifyBonePhysicsMode(model, bone, 1);
        if (model->bonePhysicsState)
            model->bonePhysicsState[bone] = 0;
    }
    app.SceneModified() = 1;
    app.LastRegisteredFrame() = std::max(app.LastRegisteredFrame(), model->maxFrame);
    PanelPaint(&app);
    SelectionReeval(&app);
    InvalidateRect(app.MainWindow(), nullptr, FALSE);
}

void PasteToTarget(MMDApp& app) {
    auto* model = RequireModel(app, L"対象へペースト");
    if (!model)
        return;
    const auto counts = app.ClipboardCounts();
    if (counts.bones == 0 && counts.morphs == 0) {
        Message(app,
                counts.displays ? L"コピーされているのは表示・IK・外部親キーのみです。"
                                  L"通常のペーストを使ってください。"
                                : L"キーがコピーされていません。先にキーを選択してコピーしてください。",
                counts.displays ? L"Only display/IK/external-parent keys are copied. "
                                  L"Use the normal paste instead."
                                : L"No keys are copied. Select and copy keys first.",
                L"対象へペースト");
        return;
    }
    const auto bones = SelectedBones(*model);
    const auto morphs = SelectedMorphs(*model);
    if (bones.empty() && morphs.empty()) {
        Message(app,
                L"ペースト先のトラック（ボーン／モーフ）が選択されていません。",
                L"No target bone/morph track is selected.", L"対象へペースト");
        return;
    }
    if (counts.bones != 0 && bones.empty()) {
        Message(app, L"ボーンキーはモーフトラックへペーストできません。",
                L"Bone keys cannot be pasted onto a morph track.", L"対象へペースト");
        return;
    }
    if (counts.morphs != 0 && morphs.empty()) {
        Message(app, L"モーフキーはボーントラックへペーストできません。",
                L"Morph keys cannot be pasted onto a bone track.", L"対象へペースト");
        return;
    }

    const int frame = app.CurrentFrame();
    app.SceneModified() = 1;
    // One undo entry covering bone and morph pastes (morph track is
    // snapshotted whole); snapshot before clearing the selection.
    BeginModelKeyUndo(*model, frame,
                      counts.bones != 0 ? counts.bones * bones.size() : 0,
                      counts.morphs != 0, false);
    mdl::ClearModelKeySelection(*model);
    bool ok = true;
    if (counts.bones != 0) {
        ResetBoneKeyCursor(model);
        for (const int bone : bones) {
            for (std::uint32_t i = 0; i < counts.bones && ok; ++i) {
                // Copy: fixed-axis correction may rewrite the record.
                auto record = app.BoneClipboard()[i];
                ok = RegisterBoneKeyAt(model, record, frame, bone);
            }
            if (!ok)
                break;
        }
    }
    if (ok && counts.morphs != 0) {
        ResetMorphKeyCursor(model);
        for (const int morph : morphs) {
            for (std::uint32_t i = 0; i < counts.morphs && ok; ++i)
                ok = RegisterMorphKeyAt(model, app.MorphClipboard()[i], frame, morph);
            if (!ok)
                break;
        }
    }
    PanelPaint(&app);
    SelectionReeval(&app);
    SeekModelFrame(*model, frame, app.PlaybackPhysicsMode());
    if (counts.bones != 0)
        app.PhysicsResetPending() = 1;
}

// ---- external parent (外部親1 / 外部親2) --------------------------------
struct RecordedChild {
    bool valid = false;
    int slot = -1;
    int bone = -1;
    const mdl::ModelRecord* model = nullptr; // identity check only
    std::wstring modelName;
    std::wstring boneName;
};
RecordedChild g_recordedChild;

mdl::BoneOrderEntry* ChildBinding(mdl::ModelRecord& model, int bone) {
    if (bone < 0 || static_cast<unsigned>(bone) >= model.boneCount || !model.boneOrderTable)
        return nullptr;
    const int slot = model.boneTable[bone].slotIndex;
    if (slot < 0 || static_cast<unsigned>(slot) >= model.boneOrderCount ||
        model.boneOrderTable[slot].boneIndex != bone)
        return nullptr;
    return &model.boneOrderTable[slot];
}

void RecordExternalParentChild(MMDApp& app) {
    auto* model = RequireModel(app, L"外部親1");
    if (!model)
        return;
    const int bone = model->selectedBone;
    if (bone < 0 || static_cast<unsigned>(bone) >= model->boneCount) {
        Message(app, L"ボーンが選択されていません。外部親を設定したいボーンを選択してください。",
                L"No bone is selected. Select the bone that should get an external parent.",
                L"外部親1");
        return;
    }
    if (!ChildBinding(*model, bone)) {
        const std::wstring text =
            English(app)
                ? L"Only move / IK bones can have an external parent (the bones listed in "
                  L"the external-parent dialog). \"" +
                      BoneName(model->boneTable[bone], true) + L"\" cannot."
                : L"外部親を設定できるのは移動可能ボーン／IKボーンのみです"
                  L"（外部親設定ダイアログの対象）。「" +
                      BoneName(model->boneTable[bone], false) + L"」は対象外です。";
        MessageBoxW(app.MainWindow(), text.c_str(), L"外部親1", MB_OK | MB_TOPMOST);
        return;
    }
    g_recordedChild = {true,
                       app.SelectedModelSlot(),
                       bone,
                       model,
                       ModelName(*model, English(app)),
                       BoneName(model->boneTable[bone], English(app))};
    const std::wstring text =
        English(app) ? L"Recorded external-parent child:\n" + g_recordedChild.modelName + L" / " +
                           g_recordedChild.boneName +
                           L"\n\nSelect the bone that should become its parent "
                           L"(switching models is fine), then press 外部親2."
                     : L"外部親を設定するボーンを記録しました。\n" + g_recordedChild.modelName +
                           L" / " + g_recordedChild.boneName +
                           L"\n\n親にしたいボーンを選択して（モデル切替可）、"
                           L"「外部親2」を押してください。";
    MessageBoxW(app.MainWindow(), text.c_str(), L"外部親1", MB_OK | MB_TOPMOST);
}

void ApplyExternalParent(MMDApp& app) {
    auto* parentModel = RequireModel(app, L"外部親2");
    if (!parentModel)
        return;
    if (!g_recordedChild.valid) {
        Message(app,
                L"外部親を設定するボーンが記録されていません。"
                L"先にそのボーンを選択して「外部親1」を押してください。",
                L"No external-parent child is recorded. Select it and press 外部親1 first.",
                L"外部親2");
        return;
    }
    mdl::ModelRecord* childModel =
        g_recordedChild.slot >= 0 && g_recordedChild.slot < kModelSlotCount
            ? app.ModelSlot(g_recordedChild.slot)
            : nullptr;
    auto* binding = childModel && childModel == g_recordedChild.model
                        ? ChildBinding(*childModel, g_recordedChild.bone)
                        : nullptr;
    if (!binding) {
        g_recordedChild.valid = false;
        Message(app,
                L"記録したボーンが無効になっています（モデルの削除・入替など）。"
                L"「外部親1」で記録し直してください。",
                L"The recorded bone is no longer valid (model deleted/replaced). "
                L"Record it again with 外部親1.",
                L"外部親2");
        return;
    }
    const int parentBone = parentModel->selectedBone;
    if (parentBone < 0 || static_cast<unsigned>(parentBone) >= parentModel->boneCount) {
        Message(app, L"親にするボーンが選択されていません。",
                L"No bone is selected to become the parent.", L"外部親2");
        return;
    }
    if (app.SelectedModelSlot() == g_recordedChild.slot && parentBone == g_recordedChild.bone) {
        Message(app, L"同じボーンを外部親にはできません。",
                L"A bone cannot be its own external parent.", L"外部親2");
        return;
    }
    const auto parentType = parentModel->boneTable[parentBone].type;
    if (!(parentType < mdl::BoneType::InertTip || parentType == mdl::BoneType::FixedAxis)) {
        Message(app,
                L"選択中のボーンは外部親にできません（外部親設定ダイアログで選べないボーンです）。",
                L"The selected bone cannot be an external parent "
                L"(it is not offered in the external-parent dialog).",
                L"外部親2");
        return;
    }

    const bool english = English(app);
    const std::wstring childLabel = ModelName(*childModel, english) + L" / " +
                                    BoneName(childModel->boneTable[g_recordedChild.bone], english);
    const std::wstring parentLabel = ModelName(*parentModel, english) + L" / " +
                                     BoneName(parentModel->boneTable[parentBone], english);
    const std::wstring text =
        english ? L"Child: " + childLabel + L"\nParent: " + parentLabel +
                      L"\n\nRegister a display/IK/external-parent key at the current frame?\n"
                      L"Yes: register the key\n"
                      L"No: set the current state only (moving the frame may revert it)\n"
                      L"Cancel: abort"
                : L"子: " + childLabel + L"\n親: " + parentLabel +
                      L"\n\n現在フレームに表示・IK・外部親キーを登録しますか？\n"
                      L"はい: キーを登録する\n"
                      L"いいえ: 現在の状態のみ設定する（フレーム移動で戻る場合があります）\n"
                      L"キャンセル: 中止";
    const int answer = MessageBoxW(app.MainWindow(), text.c_str(), L"外部親2",
                                   MB_YESNOCANCEL | MB_ICONQUESTION | MB_TOPMOST);
    if (answer == IDCANCEL)
        return;

    const int previousModel = binding->linkedModel;
    const int previousBone = binding->linkedBone;
    // Undo entry on the child model: display track + bindings snapshot
    // before the binding changes (covers both the register-key and the
    // current-state-only paths; undo applies while the child is selected).
    BeginModelKeyUndo(*childModel, app.CurrentFrame(), 0, false, true);
    binding->linkedModel = app.SelectedModelSlot();
    binding->linkedBone = parentBone;
    app.SceneModified() = 1;
    if (answer == IDYES) {
        mdl::ClearModelKeySelection(*childModel);
        RegisterDisplayKeyCurrent(childModel, app.CurrentFrame());
        const int slot = FindKeySlot(childModel->displayKeys, 0, mdl::kDisplayKeyCapacity,
                                     static_cast<std::uint32_t>(std::max(app.CurrentFrame(), 0)));
        const int bindingSlot = childModel->boneTable[g_recordedChild.bone].slotIndex;
        const auto* selectors = slot >= 0 ? mdl::SelectorStates(childModel->displayKeys[slot])
                                          : nullptr;
        if (!selectors || bindingSlot < 0 ||
            selectors[bindingSlot].modelIndex != binding->linkedModel ||
            selectors[bindingSlot].boneIndex != binding->linkedBone) {
            Message(app,
                    L"表示・IK・外部親キーを登録できませんでした（キー数の上限など）。"
                    L"外部親は設定されていません。",
                    L"Could not register the display/IK/external-parent key "
                    L"(key limit?). The external parent was not set.",
                    L"外部親2");
            binding->linkedModel = previousModel;
            binding->linkedBone = previousBone;
            return;
        }
        app.LastRegisteredFrame() = std::max(app.LastRegisteredFrame(), childModel->maxFrame);
        // Recompute the binding interval from the display keys and
        // apply the new parent at the current frame.
        SeekModelFrame(*childModel, app.CurrentFrame(), app.PlaybackPhysicsMode());
        RebuildTimelineTrackPanel(&app);
    } else {
        // Current state only. Do not seek: applying a display key
        // would overwrite the binding again. The interval is opened
        // at the current frame so pose evaluation treats the switch
        // as happening here.
        binding->windowStart = static_cast<std::uint32_t>(std::max(app.CurrentFrame(), 0));
        binding->windowEnd = 0;
    }
    PanelPaint(&app);
    SelectionReeval(&app);
    InvalidateRect(app.MainWindow(), nullptr, FALSE);
}

} // namespace

bool HandleKeyActionButton(MMDApp* app, int id) {
    if (!app)
        return false;
    switch (id) {
    case panel::kSelectAllKeysButton:
        SelectAllKeys(*app);
        return true;
    case panel::kSelectTargetKeysButton:
        SelectTargetTrackKeys(*app);
        return true;
    case panel::kPhysicsReleaseButton:
        ReleasePhysics(*app);
        return true;
    case panel::kPasteToTargetButton:
        PasteToTarget(*app);
        return true;
    case panel::kExternalParentRecordButton:
        RecordExternalParentChild(*app);
        return true;
    case panel::kExternalParentApplyButton:
        ApplyExternalParent(*app);
        return true;
    default:
        return false;
    }
}

} // namespace mikudancestudio
