#include "mikudancestudio/model.hpp"
#include "selected_keys.hpp"

#include <vector>

namespace mikudancestudio::mdl {
namespace {
bool SamePose(const BoneKey& a, const BoneKey& b) {
    // Numeric equality is intentional: signed zeros match, NaNs do not.
    return a.position[0] == b.position[0] && a.position[1] == b.position[1] &&
           a.position[2] == b.position[2] && a.rotation[0] == b.rotation[0] &&
           a.rotation[1] == b.rotation[1] && a.rotation[2] == b.rotation[2] &&
           a.rotation[3] == b.rotation[3];
}
}

// Menu 222, original x86 0x48835D..0x488AE7. Mark first and purge later:
// adjacent candidates must still be compared with their original neighbours.
std::int32_t MarkRedundantModelKeys(ModelRecord& model) {
    ClearModelKeySelection(model);

    std::int32_t deleted = 0;
    for (std::uint16_t bone = 0;
         static_cast<std::int32_t>(bone) < static_cast<std::int32_t>(model.boneCount); ++bone) {
        const BoneType type = model.boneTable[bone].type;
        if (type == BoneType::InertTip || type == BoneType::Effector)
            continue;
        BoneKey* keys = model.boneKeys;
        auto current = static_cast<std::int32_t>(keys[bone].next);
        if (current == 0)
            continue;
        auto next = static_cast<std::int32_t>(keys[current].next);
        while (next != 0) {
            const auto previous = static_cast<std::int32_t>(keys[current].previous);
            if (SamePose(keys[current], keys[previous]) && SamePose(keys[current], keys[next])) {
                ++deleted;
                keys[current].allocated = 1;
            }
            current = static_cast<std::int32_t>(keys[current].next);
            next = static_cast<std::int32_t>(keys[current].next);
        }
    }

    for (std::uint16_t morph = 0;
         static_cast<std::int32_t>(morph) < static_cast<std::int32_t>(model.morphCount); ++morph) {
        MorphKey* keys = model.morphKeys;
        auto current = static_cast<std::int32_t>(keys[morph].next);
        if (current == 0)
            continue;
        auto next = static_cast<std::int32_t>(keys[current].next);
        while (next != 0) {
            const auto previous = static_cast<std::int32_t>(keys[current].previous);
            if (keys[current].value == keys[previous].value &&
                keys[current].value == keys[next].value) {
                ++deleted;
                keys[current].allocated = 1;
            }
            current = static_cast<std::int32_t>(keys[current].next);
            next = static_cast<std::int32_t>(keys[current].next);
        }
    }

    DisplayKey* keys = model.displayKeys;
    auto current = static_cast<std::int32_t>(keys[0].next);
    if (current != 0) {
        auto next = static_cast<std::int32_t>(keys[current].next);
        while (next != 0) {
            const auto previous = static_cast<std::int32_t>(keys[current].previous);
            const DisplayKey& key = keys[current];
            const DisplayKey& before = keys[previous];
            const DisplayKey& after = keys[next];
            bool same = before.visible == key.visible && after.visible == key.visible;
            if (same) {
                for (std::int32_t i = 0; i < static_cast<std::int32_t>(model.ikChainCount); ++i) {
                    if (before.ikStates[i] != key.ikStates[i] ||
                        after.ikStates[i] != key.ikStates[i]) {
                        same = false;
                        break;
                    }
                }
            }
            if (same) {
                for (std::int32_t i = 0; i < static_cast<std::int32_t>(model.boneOrderCount); ++i) {
                    const BoneReference& state = key.selectorStates[i];
                    if (after.selectorStates[i].modelIndex != state.modelIndex ||
                        after.selectorStates[i].boneIndex != state.boneIndex ||
                        before.selectorStates[i].boneIndex != state.boneIndex ||
                        before.selectorStates[i].modelIndex != state.modelIndex) {
                        same = false;
                        break;
                    }
                }
            }
            if (same) {
                ++deleted;
                keys[current].allocated = 1;
            }
            current = static_cast<std::int32_t>(keys[current].next);
            next = static_cast<std::int32_t>(keys[current].next);
        }
    }
    return deleted;
}


namespace {
// Selected keys only: `allocated` is both the timeline selection flag on
// entry and the deletion mark DeleteMarkedModelKeys consumes, so the
// keys to delete are collected first and only written back (after
// clearing every selection flag, including categories the dialog did
// not enable and display keys, which the deletion backend would
// otherwise delete too) when at least one key is actually thinned.
// With nothing to delete the selection is left untouched.
//
// Per track the sequence is the selected keys in track order, counting
// the track root (frame-0 key) when it is selected; unselected keys
// neither count toward the interval nor are ever marked. The first and
// last selected keys are kept, as is every (interval + 1)-th selected
// key (interval 1 = delete every other selected key).
template <class Key>
void CollectThinnedTrack(const Key* keys, std::size_t capacity, std::uint32_t root,
                         int interval, std::int32_t& selected,
                         std::vector<std::uint32_t>& toDelete) {
    if (!keys || root >= capacity)
        return;
    std::int32_t total = 0;
    std::size_t visited = 0;
    for (std::uint32_t i = root; visited <= capacity; ++visited) {
        if (keys[i].allocated)
            ++total;
        const std::uint32_t next = keys[i].next;
        if (next == 0 || next >= capacity)
            break;
        i = next;
    }
    selected += total;
    if (total <= 2)
        return;
    std::int32_t position = 0;
    visited = 0;
    for (std::uint32_t i = root; visited <= capacity; ++visited) {
        if (keys[i].allocated) {
            if (position != 0 && position != total - 1 &&
                position % (interval + 1) != 0)
                toDelete.push_back(i);
            ++position;
        }
        const std::uint32_t next = keys[i].next;
        if (next == 0 || next >= capacity)
            break;
        i = next;
    }
}
} // namespace

// Returns the number marked for deletion, 0 when selected keys exist
// but none are thinned, or -1 when no eligible key is selected (the
// enabled categories only; display keys never count). On 0/-1 the
// selection is unchanged.
std::int32_t MarkThinnedModelKeys(ModelRecord& model, int interval, bool bones, bool morphs) {
    if (interval < 1)
        interval = 1;
    if (interval > 1000000)
        interval = 1000000;
    std::int32_t selected = 0;
    std::vector<std::uint32_t> boneSlots;
    std::vector<std::uint32_t> morphSlots;
    if (bones && model.boneTable) {
        for (std::uint32_t bone = 0; bone < model.boneCount; ++bone) {
            const BoneType type = model.boneTable[bone].type;
            if (type == BoneType::InertTip || type == BoneType::Effector)
                continue;
            CollectThinnedTrack(model.boneKeys, kBoneKeyCapacity, bone, interval, selected,
                                boneSlots);
        }
    }
    if (morphs) {
        for (std::uint32_t morph = 0; morph < model.morphCount; ++morph)
            CollectThinnedTrack(model.morphKeys, kMorphKeyCapacity, morph, interval, selected,
                                morphSlots);
    }
    if (selected == 0)
        return -1;
    const auto marked = static_cast<std::int32_t>(boneSlots.size() + morphSlots.size());
    if (marked == 0)
        return 0;
    ClearModelKeySelection(model);
    for (const std::uint32_t slot : boneSlots)
        model.boneKeys[slot].allocated = 1;
    for (const std::uint32_t slot : morphSlots)
        model.morphKeys[slot].allocated = 1;
    return marked;
}

} // namespace mikudancestudio::mdl
