#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {
namespace {
bool g_boneAnimationDisabled = false;
} // namespace

bool BoneAnimationDisabled() {
    return g_boneAnimationDisabled;
}

void SetBoneAnimationDisabled(bool disabled) {
    g_boneAnimationDisabled = disabled;
}
} // namespace mikudancestudio
