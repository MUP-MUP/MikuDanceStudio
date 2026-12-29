#pragma once

#include "mikudancestudio/model.hpp"

#include <cstring>
#include <string_view>
#include <unordered_map>

namespace mikudancestudio::mdl {

inline int FindNamedBone(const ModelRecord& model, const char* name) {
    for (std::uint32_t i = 0; i < model.boneCount; ++i) {
        if (std::strcmp(model.boneTable[i].name, name) == 0)
            return static_cast<int>(i);
    }
    return -1;
}

// Name -> first index, for bulk registration (VMD load, paste, range
// reinsert) where a linear FindNamedBone per record is O(records x bones).
// Keys are views into the model's own name fields: the index must not
// outlive the model, and bone/morph names must not change while it is in
// use. Registration never renames bones or morphs, so a locally built
// index stays valid for one bulk operation. A cached index keyed by model
// pointer would not be safe: a model slot can be reused for a different
// model with the same bone count, and there is no names generation to
// validate against.
//
// Only the Japanese name field is indexed, exactly as FindNamedBone and
// the morph record scan match; nameEn is deliberately not added, so
// lookup results (including first match among duplicate names) are
// unchanged.
using NameIndex = std::unordered_map<std::string_view, int>;

inline NameIndex BuildBoneNameIndex(const ModelRecord& model) {
    NameIndex index;
    index.reserve(model.boneCount);
    for (std::uint32_t i = 0; i < model.boneCount; ++i)
        index.emplace(model.boneTable[i].name, static_cast<int>(i));
    return index;
}

inline NameIndex BuildMorphNameIndex(const ModelRecord& model) {
    NameIndex index;
    index.reserve(model.morphCount);
    for (std::uint32_t i = 0; i < model.morphCount; ++i)
        index.emplace(model.morphs[i].name, static_cast<int>(i));
    return index;
}

inline int FindInNameIndex(const NameIndex& index, const char* name) {
    const auto it = index.find(std::string_view(name));
    return it == index.end() ? -1 : it->second;
}

inline int FindOppositeBone(const ModelRecord& model, const char* name) {
    constexpr char left[] = "\x8D\xB6";
    constexpr char right[] = "\x89\x45";
    // MMD ignores any prefix before the first Shift-JIS side marker.
    const auto match = [&](const char* side, const char* opposite) -> int {
        const char* marker = std::strstr(name, side);
        if (!marker)
            return -1;
        for (std::uint32_t i = 0; i < model.boneCount; ++i) {
            const char* other = std::strstr(model.boneTable[i].name, opposite);
            if (other && std::strcmp(marker + 2, other + 2) == 0)
                return static_cast<int>(i);
        }
        return -1;
    };
    const int target = match(left, right);
    return target >= 0 ? target : match(right, left);
}

} // namespace mikudancestudio::mdl
