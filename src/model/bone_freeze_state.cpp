#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {
namespace {
// 表情確認 (face check): edit camera locked in front of the head bone.
// Preview-only, not saved to PMM. (File kept from the former bone-freeze
// state so the CMake source list is unchanged.)
bool g_faceCheckEnabled = false;
int g_faceCheckSlot = -1;
int g_faceCheckBone = -1;
} // namespace

bool FaceCheckEnabled() { return g_faceCheckEnabled; }
void SetFaceCheck(bool enabled, int modelSlot, int boneIndex) {
    g_faceCheckEnabled = enabled;
    g_faceCheckSlot = enabled ? modelSlot : -1;
    g_faceCheckBone = enabled ? boneIndex : -1;
}
int FaceCheckModelSlot() { return g_faceCheckSlot; }
int FaceCheckBone() { return g_faceCheckBone; }
} // namespace mikudancestudio
