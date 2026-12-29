#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {
namespace {
bool g_boneAnimationDisabled = false;
int g_boneFreezePoseMode = 0; // 0 = current frame, 1 = initial pose
bool g_boneFreezeCameraAuto = false;
} // namespace

bool BoneAnimationDisabled() {
    return g_boneAnimationDisabled;
}

void SetBoneAnimationDisabled(bool disabled) {
    g_boneAnimationDisabled = disabled;
}

int BoneFreezePoseMode() {
    return g_boneFreezePoseMode;
}

void SetBoneFreezePoseMode(int mode) {
    g_boneFreezePoseMode = mode == 1 ? 1 : 0;
}

bool BoneFreezeCameraAuto() {
    return g_boneFreezeCameraAuto;
}

void SetBoneFreezeCameraAuto(bool enabled) {
    g_boneFreezeCameraAuto = enabled;
}
} // namespace mikudancestudio
