#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "edit_history.hpp"

#include <Windows.h>

#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"

namespace mikudancestudio {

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

// Returns false when there is nothing to undo/redo.
bool editor::ApplyGlobalHistory(MMDApp& app, bool redo) {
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

bool editor::GlobalUndoAvailable() {
    return GlobalHistory().cursor >= 0;
}

bool editor::GlobalRedoAvailable() {
    const auto& history = GlobalHistory();
    return history.cursor + 1 < static_cast<int>(history.entries.size());
}

} // namespace mikudancestudio
