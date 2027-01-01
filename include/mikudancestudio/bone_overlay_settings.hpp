#pragma once
// Bone overlay size multipliers (thickness / marker), persisted in
// %APPDATA%\MikuDanceStudio\bone_overlay.txt so they survive replacing
// the application folder. Header-only; shared by the settings dialog
// (src/window/custom_menus.cpp) and the overlay renderer
// (src/render/sprite_overlay.cpp).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <string>

namespace mikudancestudio {

inline float& BoneThicknessMultiplier() {
    static float value = 1.0f;
    return value;
}

inline float& BoneMarkerMultiplier() {
    static float value = 1.0f;
    return value;
}

inline std::wstring BoneOverlaySettingsPath() {
    wchar_t appData[MAX_PATH] = {};
    const DWORD length =
        GetEnvironmentVariableW(L"APPDATA", appData, static_cast<DWORD>(_countof(appData)));
    if (length == 0 || length >= _countof(appData))
        return {};
    std::wstring folder = appData;
    if (!folder.empty() && folder.back() != L'\\')
        folder += L'\\';
    folder += L"MikuDanceStudio\\";
    CreateDirectoryW(folder.c_str(), nullptr);
    return folder + L"bone_overlay.txt";
}

inline void LoadBoneOverlaySettings() {
    static bool loaded = false;
    if (loaded)
        return;
    loaded = true;
    const std::wstring path = BoneOverlaySettingsPath();
    if (path.empty())
        return;
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, path.c_str(), L"rt") != 0 || !stream)
        return;
    float thickness = 1.0f;
    float marker = 1.0f;
    if (fwscanf_s(stream, L"%f %f", &thickness, &marker) == 2) {
        BoneThicknessMultiplier() = std::clamp(thickness, 0.25f, 3.0f);
        BoneMarkerMultiplier() = std::clamp(marker, 0.25f, 3.0f);
    }
    fclose(stream);
}

inline void SaveBoneOverlaySettings() {
    const std::wstring path = BoneOverlaySettingsPath();
    if (path.empty())
        return;
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, path.c_str(), L"wt") != 0 || !stream)
        return;
    fwprintf(stream, L"%.3f %.3f\n", BoneThicknessMultiplier(), BoneMarkerMultiplier());
    fclose(stream);
}

// Rotation gizmo (Blender-style rings) shared state: written by the
// overlay renderer each frame (projected ring points for hit-testing),
// read by viewport input. Header-only static, like the multipliers.
struct RotationGizmoState {
    bool visible = false;
    int centerX = 0;
    int centerY = 0;
    float radiusPx = 70.0f;
    float points[3][64][2] = {};
    float axisWorld[3][3] = {};
    int previousEditMode = 0; // ViewportEditMode to restore after drag
};

inline RotationGizmoState& RotationGizmo() {
    static RotationGizmoState state;
    return state;
}

} // namespace mikudancestudio
