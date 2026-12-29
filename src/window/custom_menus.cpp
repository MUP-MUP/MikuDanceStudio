// Reorganised menu bar (user mockup, 2026-12-29):
//   ファイル | 編集 | 表示 | 物理演算 || Alembic | スクリプト | オプション
// (Alembic onward right-justified). Items are harvested from the original
// menus by command ID so JP/EN labels and check states carry over.
// オプション > 旧メニュー holds a deep copy of every original top-level
// menu, so removed items stay reachable. Also hosts the viewport
// background colour choice, recent Lua scripts, and the dark-button
// subclass painter.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commdlg.h>
#include <commctrl.h>

#include <algorithm>
#include <map>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <cstring>
#include <vector>

#include "file_dialog.hpp"
#include "mikudancestudio/menu_commands.h"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "../model/bone_position.hpp"

namespace mikudancestudio {
namespace {

HMENU g_scriptMenu = nullptr;
HMENU g_optionsMenu = nullptr;
HMENU g_viewMenu = nullptr; // 表示 (rebuilt below; hosts カメラ小窓)
bool g_cameraPipEnabled = false; // in-memory only (prototype)
int g_pipPosition = 0; // 0=右下 1=左下 2=右上 3=左上 4=右黒帯 5=左黒帯
int g_pipSizePercent = 25;
bool g_pipLoaded = false;
HMENU g_oldMenuCopy = nullptr; // オプション > 旧メニュー (copies live under it)
std::vector<HMENU> g_originalSubmenus; // parallel to copies under g_oldMenuCopy
std::vector<std::wstring> g_recentScripts;
bool g_recentScriptsLoaded = false;
constexpr std::size_t kRecentScriptLimit = 5;

// ---- viewport background colour (persisted in Data\viewport_bg.txt) ----
enum BgMode { kBgWhite = 0, kBgGray, kBgDarkGray, kBgBlack };
int g_bgMode = -1; // loaded lazily
int g_lastBlackFlag = -1;

std::wstring DataPath(MMDApp& app, const wchar_t* name) {
    return std::wstring(app.ExeDir()) + L"Data\\" + name;
}

int LoadBgMode(MMDApp& app) {
    if (g_bgMode >= 0)
        return g_bgMode;
    g_bgMode = kBgDarkGray; // default when no saved setting
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, DataPath(app, L"viewport_bg.txt").c_str(), L"rt") == 0 && stream) {
        int value = 0;
        if (fscanf_s(stream, "%d", &value) == 1 && value >= kBgWhite && value <= kBgBlack)
            g_bgMode = value;
        fclose(stream);
    }
    return g_bgMode;
}

void SaveBgMode(MMDApp& app) {
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, DataPath(app, L"viewport_bg.txt").c_str(), L"wt") == 0 && stream) {
        fprintf(stream, "%d\n", g_bgMode);
        fclose(stream);
    }
}

void LoadPipSettings(MMDApp& app) {
    if (g_pipLoaded)
        return;
    g_pipLoaded = true;
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, DataPath(app, L"pip.txt").c_str(), L"rt") == 0 && stream) {
        int pos = 0, size = 25;
        if (fscanf_s(stream, "%d %d", &pos, &size) == 2) {
            if (pos >= 0 && pos <= 5)
                g_pipPosition = pos;
            if (size == 20 || size == 25 || size == 30 || size == 40)
                g_pipSizePercent = size;
        }
        fclose(stream);
    }
}

void SavePipSettings(MMDApp& app) {
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, DataPath(app, L"pip.txt").c_str(), L"wt") == 0 && stream) {
        fprintf(stream, "%d %d\n", g_pipPosition, g_pipSizePercent);
        fclose(stream);
    }
}

// ---- bone-freeze options (Data\bone_freeze.txt: poseMode cameraAuto) ----
bool g_freezeLoaded = false;
struct CameraSnapshot {
    bool valid = false;
    float pitch = 0, yaw = 0, roll = 0, offsetX = 0, offsetY = 0, distance = -45;
};
CameraSnapshot g_freezeCamera;

void LoadFreezeSettings(MMDApp& app) {
    if (g_freezeLoaded)
        return;
    g_freezeLoaded = true;
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, DataPath(app, L"bone_freeze.txt").c_str(), L"rt") == 0 && stream) {
        int pose = 0, camera = 0;
        if (fscanf_s(stream, "%d %d", &pose, &camera) == 2) {
            SetBoneFreezePoseMode(pose);
            SetBoneFreezeCameraAuto(camera != 0);
        }
        fclose(stream);
    }
}

void SaveFreezeSettings(MMDApp& app) {
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, DataPath(app, L"bone_freeze.txt").c_str(), L"wt") == 0 && stream) {
        fprintf(stream, "%d %d\n", BoneFreezePoseMode(), BoneFreezeCameraAuto() ? 1 : 0);
        fclose(stream);
    }
}

void ApplyInitialPose(MMDApp& app) {
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        auto* model = app.ModelSlot(slot);
        if (!model || !model->boneTable)
            continue;
        for (std::uint32_t i = 0; i < model->boneCount; ++i) {
            auto& bone = model->boneTable[i];
            bone.trans[0] = bone.trans[1] = bone.trans[2] = 0.0f;
            bone.rotQuat[0] = bone.rotQuat[1] = bone.rotQuat[2] = 0.0f;
            bone.rotQuat[3] = 1.0f;
        }
    }
}

// Move the edit camera in front of the selected model's face.
void PlaceCameraAtFace(MMDApp& app) {
    auto* model = app.SelectedModel();
    if (!model || !model->boneTable || app.CameraMode())
        return;
    int head = -1;
    for (std::uint32_t i = 0; i < model->boneCount && head < 0; ++i) {
        const auto& bone = model->boneTable[i];
        if (!std::strcmp(bone.name, "\x93\xaa") || !std::strcmp(bone.nameEn, "head") ||
            !std::strcmp(bone.nameEn, "Head"))
            head = static_cast<int>(i);
    }
    if (head < 0) {
        for (std::uint32_t i = 0; i < model->boneCount && head < 0; ++i)
            if (!std::strcmp(model->boneTable[i].name, "\x8e\xf1"))
                head = static_cast<int>(i);
    }
    if (head < 0)
        head = model->centerBone;
    if (head < 0 || static_cast<unsigned>(head) >= model->boneCount)
        return;
    float headPos[3];
    BoneWorldPosition(headPos, model->boneTable[head]);
    // Reference focus, mirroring render/camera.cpp ReferencePoint().
    float focus[3] = {0, 0, 0};
    if (app.CameraReferenceMode() == CameraAttachmentReference::ModelRoot &&
        static_cast<unsigned>(model->centerBone) < model->boneCount) {
        const auto& m = model->boneTable[model->centerBone].matInit;
        focus[0] = m[12]; focus[1] = m[13]; focus[2] = m[14];
    } else if (app.CameraReferenceMode() == CameraAttachmentReference::SelectedBone &&
               model->selectedBone >= 0 &&
               static_cast<unsigned>(model->selectedBone) < model->boneCount) {
        BoneWorldPosition(focus, model->boneTable[model->selectedBone]);
    }
    g_freezeCamera = {true, app.CameraPitch(), app.CameraYaw(), app.CameraRoll(),
                      app.ViewOffsetX(), app.ViewOffsetY(), app.CameraDistance()};
    app.CameraPitch() = app.CameraYaw() = app.CameraRoll() = 0.0f;
    app.ViewOffsetX() = headPos[0] - focus[0];
    app.ViewOffsetY() = headPos[1] - focus[1];
    app.CameraDistance() = (headPos[2] - focus[2]) - 12.0f;
    PostViewRefresh(&app);
}

void RestoreFreezeCamera(MMDApp& app) {
    if (!g_freezeCamera.valid)
        return;
    app.CameraPitch() = g_freezeCamera.pitch;
    app.CameraYaw() = g_freezeCamera.yaw;
    app.CameraRoll() = g_freezeCamera.roll;
    app.ViewOffsetX() = g_freezeCamera.offsetX;
    app.ViewOffsetY() = g_freezeCamera.offsetY;
    app.CameraDistance() = g_freezeCamera.distance;
    g_freezeCamera.valid = false;
    PostViewRefresh(&app);
}

void SetBgMode(MMDApp& app, int mode) {
    g_bgMode = mode;
    // Keep the standard PMM black-background flag consistent so projects
    // handed back to original MMD keep black/white semantics.
    app.state.blackBackgroundEnabled = mode == kBgBlack ? 1 : 0;
    g_lastBlackFlag = app.state.blackBackgroundEnabled;
    SaveBgMode(app);
    SyncCustomMenuChecks(&app);
    InvalidateRect(app.MainWindow(), nullptr, FALSE);
}

// ---- recent scripts (Data\recent_scripts.txt, UTF-8) ----
void LoadRecentScripts(MMDApp& app) {
    if (g_recentScriptsLoaded)
        return;
    g_recentScriptsLoaded = true;
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, DataPath(app, L"recent_scripts.txt").c_str(), L"rb") != 0 || !stream)
        return;
    char line[1024];
    while (std::fgets(line, sizeof(line), stream) &&
           g_recentScripts.size() < kRecentScriptLimit) {
        std::string utf8(line);
        while (!utf8.empty() && (utf8.back() == '\n' || utf8.back() == '\r'))
            utf8.pop_back();
        if (utf8.empty())
            continue;
        const int size = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
        if (size <= 1)
            continue;
        std::wstring wide(static_cast<std::size_t>(size - 1), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, wide.data(), size);
        g_recentScripts.push_back(wide);
    }
    std::fclose(stream);
}

void SaveRecentScripts(MMDApp& app) {
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, DataPath(app, L"recent_scripts.txt").c_str(), L"wb") != 0 || !stream)
        return;
    for (const auto& path : g_recentScripts) {
        const int size =
            WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, nullptr, 0, nullptr, nullptr);
        if (size <= 1)
            continue;
        std::string utf8(static_cast<std::size_t>(size - 1), '\0');
        WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, utf8.data(), size, nullptr, nullptr);
        std::fwrite(utf8.data(), 1, utf8.size(), stream);
        std::fputc('\n', stream);
    }
    std::fclose(stream);
}

std::wstring MenuLabel(const std::wstring& path) {
    const std::size_t slash = path.find_last_of(L"\\/");
    std::wstring label = slash == std::wstring::npos ? path : path.substr(slash + 1);
    for (std::size_t pos = 0; (pos = label.find(L'&', pos)) != std::wstring::npos; pos += 2)
        label.insert(pos, 1, L'&');
    return label;
}

void RefreshScriptMenu(MMDApp& app) {
    if (!g_scriptMenu)
        return;
    LoadRecentScripts(app);
    while (GetMenuItemCount(g_scriptMenu) > 0)
        RemoveMenu(g_scriptMenu, 0, MF_BYPOSITION);
    AppendMenuW(g_scriptMenu, MF_STRING, MDS_CMD_SCRIPT_LOAD,
                app.EnglishUI() ? L"Load script..." : L"スクリプト読み込み...");
    AppendMenuW(g_scriptMenu, MF_SEPARATOR, 0, nullptr);
    if (g_recentScripts.empty()) {
        AppendMenuW(g_scriptMenu, MF_STRING | MF_GRAYED, 0,
                    app.EnglishUI() ? L"(no recent scripts)" : L"(最近使ったスクリプトなし)");
    } else {
        for (std::size_t i = 0; i < g_recentScripts.size(); ++i) {
            const bool exists =
                GetFileAttributesW(g_recentScripts[i].c_str()) != INVALID_FILE_ATTRIBUTES;
            AppendMenuW(g_scriptMenu, MF_STRING | (exists ? 0 : MF_GRAYED),
                        MDS_CMD_RECENT_SCRIPT_FIRST + static_cast<UINT>(i),
                        MenuLabel(g_recentScripts[i]).c_str());
        }
    }
}

void RunScriptPath(MMDApp& app, const std::wstring& path) {
    LoadRecentScripts(app);
    g_recentScripts.erase(
        std::remove_if(g_recentScripts.begin(), g_recentScripts.end(),
                       [&](const std::wstring& item) {
                           return _wcsicmp(item.c_str(), path.c_str()) == 0;
                       }),
        g_recentScripts.end());
    g_recentScripts.insert(g_recentScripts.begin(), path);
    if (g_recentScripts.size() > kRecentScriptLimit)
        g_recentScripts.resize(kRecentScriptLimit);
    SaveRecentScripts(app);
    RefreshScriptMenu(app);
    RunLuaScript(&app, path.c_str());
}

// ---- deep menu copy for オプション > 旧メニュー ----
HMENU CopyMenuTree(HMENU source) {
    HMENU copy = CreatePopupMenu();
    const int count = GetMenuItemCount(source);
    for (int i = 0; i < count; ++i) {
        MENUITEMINFOW info{};
        info.cbSize = sizeof(info);
        info.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_SUBMENU;
        if (!GetMenuItemInfoW(source, static_cast<UINT>(i), TRUE, &info))
            continue;
        wchar_t text[256] = {};
        MENUITEMINFOW textInfo{};
        textInfo.cbSize = sizeof(textInfo);
        textInfo.fMask = MIIM_STRING;
        textInfo.dwTypeData = text;
        textInfo.cch = static_cast<UINT>(_countof(text));
        GetMenuItemInfoW(source, static_cast<UINT>(i), TRUE, &textInfo);

        MENUITEMINFOW item{};
        item.cbSize = sizeof(item);
        item.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_STRING;
        item.fType = info.fType;
        item.fState = info.fState;
        item.wID = info.wID;
        item.dwTypeData = text;
        if (info.hSubMenu) {
            item.fMask |= MIIM_SUBMENU;
            item.hSubMenu = CopyMenuTree(info.hSubMenu);
        }
        InsertMenuItemW(copy, static_cast<UINT>(i), TRUE, &item);
    }
    return copy;
}

// CheckMenuItem(MF_BYCOMMAND) updates the first match in the bar (the
// reorganised menus), so mirror those states into the 旧メニュー copies
// by command ID whenever a popup opens. Items that only exist in the
// copies are updated directly by CheckMenuItem and left alone here.
void CollectMenuStates(HMENU menu, std::map<UINT, UINT>& states, HMENU skipSubtree) {
    const int count = GetMenuItemCount(menu);
    for (int i = 0; i < count; ++i) {
        MENUITEMINFOW info{};
        info.cbSize = sizeof(info);
        info.fMask = MIIM_STATE | MIIM_ID | MIIM_SUBMENU;
        if (!GetMenuItemInfoW(menu, static_cast<UINT>(i), TRUE, &info))
            continue;
        if (info.hSubMenu) {
            if (info.hSubMenu != skipSubtree)
                CollectMenuStates(info.hSubMenu, states, skipSubtree);
        } else if (info.wID != 0 && states.find(info.wID) == states.end()) {
            states[info.wID] = info.fState;
        }
    }
}

void ApplyMenuStates(HMENU menu, const std::map<UINT, UINT>& states) {
    const int count = GetMenuItemCount(menu);
    for (int i = 0; i < count; ++i) {
        MENUITEMINFOW info{};
        info.cbSize = sizeof(info);
        info.fMask = MIIM_ID | MIIM_SUBMENU;
        if (!GetMenuItemInfoW(menu, static_cast<UINT>(i), TRUE, &info))
            continue;
        if (info.hSubMenu) {
            ApplyMenuStates(info.hSubMenu, states);
        } else {
            const auto found = states.find(info.wID);
            if (found != states.end()) {
                MENUITEMINFOW state{};
                state.cbSize = sizeof(state);
                state.fMask = MIIM_STATE;
                state.fState = found->second;
                SetMenuItemInfoW(menu, static_cast<UINT>(i), TRUE, &state);
            }
        }
    }
}

struct HarvestedItem {
    std::wstring label;
    UINT state = 0;
};

void HarvestMenuItems(HMENU menu, std::map<UINT, HarvestedItem>& items) {
    const int count = GetMenuItemCount(menu);
    for (int i = 0; i < count; ++i) {
        MENUITEMINFOW info{};
        info.cbSize = sizeof(info);
        info.fMask = MIIM_STATE | MIIM_ID | MIIM_SUBMENU | MIIM_FTYPE;
        if (!GetMenuItemInfoW(menu, static_cast<UINT>(i), TRUE, &info))
            continue;
        if (info.hSubMenu) {
            HarvestMenuItems(info.hSubMenu, items);
        } else if (info.wID != 0 && !(info.fType & MFT_SEPARATOR) &&
                   items.find(info.wID) == items.end()) {
            wchar_t text[256] = {};
            GetMenuStringW(menu, static_cast<UINT>(i), text,
                           static_cast<int>(_countof(text)), MF_BYPOSITION);
            items[info.wID] = HarvestedItem{text, info.fState};
        }
    }
}

// Build a popup from command IDs (-1 = separator), reusing harvested
// labels/states so English mode and check marks survive the move.
HMENU BuildMenuFromIds(const std::map<UINT, HarvestedItem>& items, const int* ids,
                       std::size_t count) {
    HMENU menu = CreatePopupMenu();
    for (std::size_t i = 0; i < count; ++i) {
        if (ids[i] < 0) {
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            continue;
        }
        const auto found = items.find(static_cast<UINT>(ids[i]));
        if (found == items.end())
            continue;
        UINT flags = MF_STRING;
        if (found->second.state & MF_GRAYED)
            flags |= MF_GRAYED;
        if (found->second.state & MF_CHECKED)
            flags |= MF_CHECKED;
        AppendMenuW(menu, flags, static_cast<UINT>(ids[i]), found->second.label.c_str());
    }
    return menu;
}

bool IsDynamicRecentSubmenu(HMENU submenu, const wchar_t* label) {
    if (label && (wcsstr(label, L"最近") || wcsstr(label, L"Recent")))
        return true;
    const int count = GetMenuItemCount(submenu);
    for (int i = 0; i < count; ++i) {
        const UINT id = GetMenuItemID(submenu, i);
        if ((id >= MDS_CMD_RECENT_PROJECT_FIRST && id <= MDS_CMD_RECENT_PROJECT_LAST) ||
            (id >= MDS_CMD_RECENT_MODEL_FIRST && id <= MDS_CMD_RECENT_MODEL_LAST))
            return true;
    }
    return false;
}


// ---- auto-backup (Data\autosave.txt: interval minutes, 0 = off) ----
int g_autosaveMinutes = -1; // loaded lazily; default 5
ULONGLONG g_lastBackupTick = 0;
constexpr UINT_PTR kAutosaveTimerId = 0xAB01;

int LoadAutosaveMinutes(MMDApp& app) {
    if (g_autosaveMinutes >= 0)
        return g_autosaveMinutes;
    g_autosaveMinutes = 5;
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, DataPath(app, L"autosave.txt").c_str(), L"rt") == 0 && stream) {
        int value = -1;
        if (fscanf_s(stream, "%d", &value) == 1 &&
            (value == 0 || value == 1 || value == 5 || value == 10 || value == 30))
            g_autosaveMinutes = value;
        fclose(stream);
    }
    return g_autosaveMinutes;
}

void SetAutosaveMinutes(MMDApp& app, int minutes) {
    g_autosaveMinutes = minutes;
    g_lastBackupTick = GetTickCount64();
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, DataPath(app, L"autosave.txt").c_str(), L"wt") == 0 && stream) {
        fprintf(stream, "%d\n", minutes);
        fclose(stream);
    }
    SyncCustomMenuChecks(&app);
}

void PruneBackups(const std::wstring& dir, const std::wstring& prefix) {
    // Keep at most 50 backups for this project (oldest deleted first;
    // timestamped names sort chronologically).
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileW((dir + L"\\" + prefix + L"_*.pmm").c_str(), &data);
    if (find == INVALID_HANDLE_VALUE)
        return;
    do {
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            names.emplace_back(data.cFileName);
    } while (FindNextFileW(find, &data));
    FindClose(find);
    if (names.size() <= 50)
        return;
    std::sort(names.begin(), names.end());
    for (std::size_t i = 0; i + 50 < names.size(); ++i)
        DeleteFileW((dir + L"\\" + names[i]).c_str());
}

} // namespace

void TickAutoBackup(MMDApp* app) {
    if (!app)
        return;
    const int minutes = LoadAutosaveMinutes(*app);
    if (minutes <= 0)
        return;
    const ULONGLONG now = GetTickCount64();
    if (g_lastBackupTick == 0) {
        g_lastBackupTick = now;
        return;
    }
    if (now - g_lastBackupTick < static_cast<ULONGLONG>(minutes) * 60000ull)
        return;
    // Only with a saved project path, and never while playing/recording:
    // retry on the next timer tick instead.
    const wchar_t* project = app->EnvFileName();
    if (!project || !*project || app->PlaybackActive() || app->RecordingWindow())
        return;
    g_lastBackupTick = now;
    std::wstring path(project);
    const std::size_t slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos)
        return;
    const std::wstring dir = path.substr(0, slash);
    std::wstring stem = path.substr(slash + 1);
    const std::size_t dot = stem.find_last_of(L'.');
    if (dot != std::wstring::npos)
        stem = stem.substr(0, dot);
    const std::wstring backupDir = dir + L"\\backup";
    CreateDirectoryW(backupDir.c_str(), nullptr);
    SYSTEMTIME time{};
    GetLocalTime(&time);
    wchar_t stamp[32] = {};
    swprintf_s(stamp, L"_%04d%02d%02d_%02d%02d%02d", time.wYear, time.wMonth, time.wDay,
               time.wHour, time.wMinute, time.wSecond);
    const std::wstring backup = backupDir + L"\\" + stem + stamp + L".pmm";
    if (SaveSceneBackup(*app, backup.c_str()))
        PruneBackups(backupDir, stem);
}

namespace {
// ---- dark buttons (subclass painter; styles/behaviour unchanged) ----
LRESULT CALLBACK DarkButtonProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                UINT_PTR, DWORD_PTR) {
    if (msg != WM_PAINT && msg != WM_ERASEBKGND)
        return DefSubclassProc(hwnd, msg, wParam, lParam);
    if (msg == WM_ERASEBKGND)
        return 1;

    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(hwnd, &paint);
    RECT rect{};
    GetClientRect(hwnd, &rect);
    const LONG style = GetWindowLongW(hwnd, GWL_STYLE);
    const LONG type = style & BS_TYPEMASK;
    const bool pushLike = (style & BS_PUSHLIKE) != 0;
    const bool enabled = IsWindowEnabled(hwnd) != FALSE;
    const LRESULT state = SendMessageW(hwnd, BM_GETSTATE, 0, 0);
    const bool pressed = (state & BST_PUSHED) != 0;
    const bool checked = SendMessageW(hwnd, BM_GETCHECK, 0, 0) == BST_CHECKED;
    const bool focused = GetFocus() == hwnd;

    wchar_t text[128] = {};
    GetWindowTextW(hwnd, text, static_cast<int>(_countof(text)));
    HFONT font = reinterpret_cast<HFONT>(SendMessageW(hwnd, WM_GETFONT, 0, 0));
    HGDIOBJ oldFont = font ? SelectObject(dc, font) : nullptr;
    SetBkMode(dc, TRANSPARENT);

    if (pushLike || type == BS_PUSHBUTTON || type == BS_DEFPUSHBUTTON) {
        COLORREF face = RGB(0x3A, 0x3A, 0x3E);
        COLORREF border = RGB(0x5A, 0x5A, 0x60);
        COLORREF label = enabled ? RGB(0xE8, 0xE8, 0xEA) : RGB(0x77, 0x77, 0x7C);
        if (checked) { // 影 / 物理 toggles: teal accent
            face = RGB(0x13, 0x4E, 0x4A);
            border = RGB(0x2D, 0xD4, 0xBF);
            label = RGB(0xFF, 0xFF, 0xFF);
        } else if (pressed) {
            face = RGB(0x2B, 0x2B, 0x2E);
        }
        if (focused && !checked)
            border = RGB(0x14, 0xB8, 0xA6);
        HBRUSH brush = CreateSolidBrush(face);
        FillRect(dc, &rect, brush);
        DeleteObject(brush);
        HPEN pen = CreatePen(PS_SOLID, 1, border);
        HGDIOBJ oldPen = SelectObject(dc, pen);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Rectangle(dc, rect.left, rect.top, rect.right, rect.bottom);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(pen);
        SetTextColor(dc, label);
        RECT textRect = rect;
        if (pressed)
            OffsetRect(&textRect, 1, 1);
        DrawTextW(dc, text, -1, &textRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else if (type == BS_CHECKBOX || type == BS_AUTOCHECKBOX || type == BS_RADIOBUTTON ||
               type == BS_AUTORADIOBUTTON) {
        HBRUSH bg = CreateSolidBrush(RGB(0x2B, 0x2B, 0x2E));
        FillRect(dc, &rect, bg);
        DeleteObject(bg);
        const int box = 13;
        const int top = rect.top + ((rect.bottom - rect.top) - box) / 2;
        RECT boxRect{rect.left + 1, top, rect.left + 1 + box, top + box};
        HBRUSH boxBrush = CreateSolidBrush(checked ? RGB(0x14, 0xB8, 0xA6) : RGB(0x3A, 0x3A, 0x3E));
        FillRect(dc, &boxRect, boxBrush);
        DeleteObject(boxBrush);
        HPEN pen = CreatePen(PS_SOLID, 1, RGB(0x5A, 0x5A, 0x60));
        HGDIOBJ oldPen = SelectObject(dc, pen);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Rectangle(dc, boxRect.left, boxRect.top, boxRect.right, boxRect.bottom);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(pen);
        if (checked) {
            SetTextColor(dc, RGB(0xFF, 0xFF, 0xFF));
            DrawTextW(dc, L"✓", -1, &boxRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        SetTextColor(dc, enabled ? RGB(0xE8, 0xE8, 0xEA) : RGB(0x77, 0x77, 0x7C));
        RECT textRect{rect.left + box + 5, rect.top, rect.right, rect.bottom};
        DrawTextW(dc, text, -1, &textRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    } else {
        if (oldFont)
            SelectObject(dc, oldFont);
        EndPaint(hwnd, &paint);
        return DefSubclassProc(hwnd, msg, wParam, lParam);
    }
    if (oldFont)
        SelectObject(dc, oldFont);
    EndPaint(hwnd, &paint);
    return 0;
}

BOOL CALLBACK DarkenChild(HWND child, LPARAM) {
    wchar_t className[32] = {};
    GetClassNameW(child, className, static_cast<int>(_countof(className)));
    if (_wcsicmp(className, L"BUTTON") == 0) {
        const LONG type = GetWindowLongW(child, GWL_STYLE) & BS_TYPEMASK;
        if (type != BS_GROUPBOX)
            SetWindowSubclass(child, DarkButtonProc, 0xDA12, 0);
    }
    EnumChildWindows(child, DarkenChild, 0);
    return TRUE;
}

} // namespace

std::uint32_t ViewportClearColor(MMDApp* app) {
    const int mode = LoadBgMode(*app);
    const int blackFlag = app->state.blackBackgroundEnabled != 0 ? 1 : 0;
    if (g_lastBlackFlag < 0)
        g_lastBlackFlag = blackFlag;
    if (blackFlag != g_lastBlackFlag) {
        // Old menu / D key / PMM load flipped the standard flag: follow it.
        g_lastBlackFlag = blackFlag;
        g_bgMode = blackFlag ? kBgBlack : kBgWhite;
        SaveBgMode(*app);
        SyncCustomMenuChecks(app);
        return blackFlag ? 0xFF000000u : 0xFFFFFFFFu;
    }
    switch (mode) {
    case kBgGray:
        return 0xFF808080u;
    case kBgDarkGray:
        return 0xFF404040u;
    case kBgBlack:
        return 0xFF000000u;
    default:
        return 0xFFFFFFFFu;
    }
}

void SyncCustomMenuChecks(MMDApp* app) {
    if (g_oldMenuCopy) {
        if (HMENU menu = GetMenu(app->MainWindow())) {
            std::map<UINT, UINT> states;
            CollectMenuStates(menu, states, g_oldMenuCopy);
            ApplyMenuStates(g_oldMenuCopy, states);
        }
    }
    if (HWND button = GetDlgItem(app->MainWindow(), panel::kBoneDisableButton))
        SendMessageW(button, BM_SETCHECK,
                     BoneAnimationDisabled() ? BST_CHECKED : BST_UNCHECKED, 0);
    if (g_viewMenu) {
        CheckMenuItem(g_viewMenu, MDS_CMD_TOGGLE_CAMERA_PIP,
                      MF_BYCOMMAND | (g_cameraPipEnabled ? MF_CHECKED : MF_UNCHECKED));
    }
    if (g_optionsMenu) {
        const int mode = LoadBgMode(*app);
        CheckMenuRadioItem(g_optionsMenu, MDS_CMD_BG_WHITE, MDS_CMD_BG_BLACK,
                           MDS_CMD_BG_WHITE + static_cast<UINT>(mode), MF_BYCOMMAND);
        const int minutes = LoadAutosaveMinutes(*app);
        const UINT autosaveId = minutes == 0    ? MDS_CMD_AUTOSAVE_OFF
                                : minutes == 1  ? MDS_CMD_AUTOSAVE_1MIN
                                : minutes == 10 ? MDS_CMD_AUTOSAVE_10MIN
                                : minutes == 30 ? MDS_CMD_AUTOSAVE_30MIN
                                                : MDS_CMD_AUTOSAVE_5MIN;
        CheckMenuRadioItem(g_optionsMenu, MDS_CMD_AUTOSAVE_OFF, MDS_CMD_AUTOSAVE_30MIN,
                           autosaveId, MF_BYCOMMAND);
        LoadPipSettings(*app);
        CheckMenuRadioItem(g_optionsMenu, MDS_CMD_PIP_POS_BOTTOM_RIGHT,
                           MDS_CMD_PIP_POS_LEFT_BAR,
                           MDS_CMD_PIP_POS_BOTTOM_RIGHT + static_cast<UINT>(g_pipPosition),
                           MF_BYCOMMAND);
        const UINT pipSizeId = g_pipSizePercent <= 20   ? MDS_CMD_PIP_SIZE_SMALL
                               : g_pipSizePercent >= 40 ? MDS_CMD_PIP_SIZE_LARGE
                                                        : MDS_CMD_PIP_SIZE_MEDIUM;
        CheckMenuRadioItem(g_optionsMenu, MDS_CMD_PIP_SIZE_SMALL, MDS_CMD_PIP_SIZE_LARGE,
                           pipSizeId, MF_BYCOMMAND);
        LoadFreezeSettings(*app);
        CheckMenuRadioItem(g_optionsMenu, MDS_CMD_FREEZE_POSE_CURRENT,
                           MDS_CMD_FREEZE_POSE_INITIAL,
                           MDS_CMD_FREEZE_POSE_CURRENT +
                               static_cast<UINT>(BoneFreezePoseMode()),
                           MF_BYCOMMAND);
        CheckMenuItem(g_optionsMenu, MDS_CMD_FREEZE_CAMERA_AUTO,
                      MF_BYCOMMAND | (BoneFreezeCameraAuto() ? MF_CHECKED : MF_UNCHECKED));
    }
}

void SetupCustomMenus(MMDApp* app) {
    HWND window = app->MainWindow();
    HMENU menu = GetMenu(window);
    if (!menu)
        return;
    const bool english = app->EnglishUI() != 0;

    // Detach the dynamic recent submenus from the original file menu so
    // the 旧メニュー snapshot stays the plain original structure; they
    // are re-inserted into the reorganised file menu below.
    if (HMENU fileMenu = GetSubMenu(menu, 0)) {
        for (int i = GetMenuItemCount(fileMenu) - 1; i >= 0; --i) {
            HMENU submenu = GetSubMenu(fileMenu, i);
            if (!submenu)
                continue;
            wchar_t text[128] = {};
            GetMenuStringW(fileMenu, static_cast<UINT>(i), text,
                           static_cast<int>(_countof(text)), MF_BYPOSITION);
            if (IsDynamicRecentSubmenu(submenu, text))
                RemoveMenu(fileMenu, static_cast<UINT>(i), MF_BYPOSITION);
        }
        // Drop a trailing separator left by the old recent-projects slot.
        const int count = GetMenuItemCount(fileMenu);
        if (count > 0) {
            MENUITEMINFOW info{};
            info.cbSize = sizeof(info);
            info.fMask = MIIM_FTYPE;
            if (GetMenuItemInfoW(fileMenu, static_cast<UINT>(count - 1), TRUE, &info) &&
                (info.fType & MFT_SEPARATOR))
                RemoveMenu(fileMenu, static_cast<UINT>(count - 1), MF_BYPOSITION);
        }
    }

    // Snapshot the original top-level menus for オプション > 旧メニュー,
    // and harvest every item by command ID for the reorganised menus.
    g_oldMenuCopy = CreatePopupMenu();
    std::map<UINT, HarvestedItem> items;
    std::vector<std::wstring> topLabels;
    const int topCount = GetMenuItemCount(menu);
    for (int i = 0; i < topCount; ++i) {
        HMENU submenu = GetSubMenu(menu, i);
        wchar_t text[128] = {};
        GetMenuStringW(menu, static_cast<UINT>(i), text, static_cast<int>(_countof(text)),
                       MF_BYPOSITION);
        topLabels.emplace_back(text);
        g_originalSubmenus.push_back(submenu);
        if (submenu) {
            HarvestMenuItems(submenu, items);
            AppendMenuW(g_oldMenuCopy, MF_POPUP,
                        reinterpret_cast<UINT_PTR>(CopyMenuTree(submenu)), text);
        } else {
            MENUITEMINFOW info{};
            info.cbSize = sizeof(info);
            info.fMask = MIIM_ID | MIIM_STATE;
            GetMenuItemInfoW(menu, static_cast<UINT>(i), TRUE, &info);
            AppendMenuW(g_oldMenuCopy, MF_STRING | (info.fState & MF_GRAYED), info.wID, text);
        }
    }
    const auto topLabel = [&](std::size_t index, const wchar_t* fallback) {
        return index < topLabels.size() && !topLabels[index].empty() ? topLabels[index].c_str()
                                                                      : fallback;
    };

    // Reorganised menus (target structure from the user's mockup).
    static constexpr int kFileIds[] = {204, 205, 207, 208, -1, 223, -1, 209,
                                       210, -1, 206, -1, 200};
    static constexpr int kEditIds[] = {300, 302, -1, 222, -1, 237, 238, 239, 240, 241, -1,
                                       242, -1, 217, 220, 218, -1, 250, -1, 255, 256, 257,
                                       258, -1, 251, 252, -1, 229, 230};
    static constexpr int kViewIds[] = {212, -1, 280, 211, 215, 221, 287, 290, -1, 234, 235, 236};
    static constexpr int kPhysicsIds[] = {269, 265, 270, 272, -1, 271, -1, 264, -1, 266,
                                          268, -1, 285, -1, 273, 274, 275};
    HMENU newFile = BuildMenuFromIds(items, kFileIds, _countof(kFileIds));
    HMENU newEdit = BuildMenuFromIds(items, kEditIds, _countof(kEditIds));
    HMENU newView = BuildMenuFromIds(items, kViewIds, _countof(kViewIds));
    // 情報 button removed; its FPS toggle lives here as フレームレート表示.
    ModifyMenuW(newView, MDS_CMD_TOGGLE_INFORMATION, MF_BYCOMMAND | MF_STRING,
                MDS_CMD_TOGGLE_INFORMATION,
                english ? L"Frame rate display" : L"フレームレート表示");
    // カメラ小窓 is a new command with no original-menu item to harvest, so
    // it cannot go in kViewIds (BuildMenuFromIds skips unknown IDs);
    // append it directly. It has no 旧メニュー copy to keep in sync.
    AppendMenuW(newView, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(newView, MF_STRING | (g_cameraPipEnabled ? MF_CHECKED : MF_UNCHECKED),
                MDS_CMD_TOGGLE_CAMERA_PIP, english ? L"Camera PiP" : L"カメラ小窓");
    g_viewMenu = newView;
    HMENU newPhysics = BuildMenuFromIds(items, kPhysicsIds, _countof(kPhysicsIds));

    g_scriptMenu = CreatePopupMenu();
    g_optionsMenu = CreatePopupMenu();
    // オプション: バージョン情報 (201), ビュー背景色, sep, 旧メニュー.
    {
        static constexpr int kOptionsIds[] = {201};
        HMENU head = BuildMenuFromIds(items, kOptionsIds, _countof(kOptionsIds));
        while (GetMenuItemCount(head) > 0) {
            MENUITEMINFOW info{};
            info.cbSize = sizeof(info);
            info.fMask = MIIM_STATE | MIIM_ID | MIIM_FTYPE;
            GetMenuItemInfoW(head, 0, TRUE, &info);
            wchar_t text[256] = {};
            GetMenuStringW(head, 0, text, static_cast<int>(_countof(text)), MF_BYPOSITION);
            AppendMenuW(g_optionsMenu, MF_STRING | (info.fState & (MF_GRAYED | MF_CHECKED)),
                        info.wID, text);
            RemoveMenu(head, 0, MF_BYPOSITION);
        }
        DestroyMenu(head);
    }
    HMENU bgMenu = CreatePopupMenu();
    AppendMenuW(bgMenu, MF_STRING, MDS_CMD_BG_WHITE, english ? L"White" : L"白");
    AppendMenuW(bgMenu, MF_STRING, MDS_CMD_BG_GRAY, english ? L"Gray" : L"グレー");
    AppendMenuW(bgMenu, MF_STRING, MDS_CMD_BG_DARK_GRAY, english ? L"Dark gray" : L"ダークグレー");
    AppendMenuW(bgMenu, MF_STRING, MDS_CMD_BG_BLACK, english ? L"Black" : L"黒");
    AppendMenuW(g_optionsMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(bgMenu),
                english ? L"Viewport background" : L"ビュー背景色");
    HMENU autosaveMenu = CreatePopupMenu();
    AppendMenuW(autosaveMenu, MF_STRING, MDS_CMD_AUTOSAVE_OFF, english ? L"Off" : L"オフ");
    AppendMenuW(autosaveMenu, MF_STRING, MDS_CMD_AUTOSAVE_1MIN, english ? L"1 min" : L"1分");
    AppendMenuW(autosaveMenu, MF_STRING, MDS_CMD_AUTOSAVE_5MIN, english ? L"5 min" : L"5分");
    AppendMenuW(autosaveMenu, MF_STRING, MDS_CMD_AUTOSAVE_10MIN, english ? L"10 min" : L"10分");
    AppendMenuW(autosaveMenu, MF_STRING, MDS_CMD_AUTOSAVE_30MIN, english ? L"30 min" : L"30分");
    AppendMenuW(g_optionsMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(autosaveMenu),
                english ? L"Auto-backup interval" : L"自動バックアップ間隔");
    LoadPipSettings(*app);
    HMENU pipMenu = CreatePopupMenu();
    HMENU pipPosMenu = CreatePopupMenu();
    AppendMenuW(pipPosMenu, MF_STRING, MDS_CMD_PIP_POS_BOTTOM_RIGHT, english ? L"Bottom right" : L"右下");
    AppendMenuW(pipPosMenu, MF_STRING, MDS_CMD_PIP_POS_BOTTOM_LEFT, english ? L"Bottom left" : L"左下");
    AppendMenuW(pipPosMenu, MF_STRING, MDS_CMD_PIP_POS_TOP_RIGHT, english ? L"Top right" : L"右上");
    AppendMenuW(pipPosMenu, MF_STRING, MDS_CMD_PIP_POS_TOP_LEFT, english ? L"Top left" : L"左上");
    AppendMenuW(pipPosMenu, MF_STRING, MDS_CMD_PIP_POS_RIGHT_BAR, english ? L"Right black bar" : L"右黒帯");
    AppendMenuW(pipPosMenu, MF_STRING, MDS_CMD_PIP_POS_LEFT_BAR, english ? L"Left black bar" : L"左黒帯");
    AppendMenuW(pipMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(pipPosMenu),
                english ? L"Position" : L"位置");
    HMENU pipSizeMenu = CreatePopupMenu();
    AppendMenuW(pipSizeMenu, MF_STRING, MDS_CMD_PIP_SIZE_SMALL, english ? L"Small (20%)" : L"小（20%）");
    AppendMenuW(pipSizeMenu, MF_STRING, MDS_CMD_PIP_SIZE_MEDIUM, english ? L"Medium (25%)" : L"中（25%）");
    AppendMenuW(pipSizeMenu, MF_STRING, MDS_CMD_PIP_SIZE_LARGE, english ? L"Large (40%)" : L"大（40%）");
    AppendMenuW(pipMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(pipSizeMenu),
                english ? L"Size" : L"サイズ");
    AppendMenuW(g_optionsMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(pipMenu),
                english ? L"Camera PiP" : L"カメラ小窓");
    LoadFreezeSettings(*app);
    HMENU freezeMenu = CreatePopupMenu();
    HMENU freezePoseMenu = CreatePopupMenu();
    AppendMenuW(freezePoseMenu, MF_STRING, MDS_CMD_FREEZE_POSE_CURRENT,
                english ? L"Current frame pose" : L"現在フレームのポーズ");
    AppendMenuW(freezePoseMenu, MF_STRING, MDS_CMD_FREEZE_POSE_INITIAL,
                english ? L"Initial pose" : L"モデル初期ポーズ");
    AppendMenuW(freezeMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(freezePoseMenu),
                english ? L"Freeze pose" : L"停止ポーズ");
    AppendMenuW(freezeMenu, MF_STRING, MDS_CMD_FREEZE_CAMERA_AUTO,
                english ? L"Auto-place camera at face" : L"カメラを顔の正面へ自動配置");
    AppendMenuW(g_optionsMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(freezeMenu),
                english ? L"Bone freeze" : L"ボーン無効");
    AppendMenuW(g_optionsMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(g_optionsMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(g_oldMenuCopy),
                english ? L"Legacy menu" : L"旧メニュー");

    // Replace the whole bar. Original submenus stay alive (detached) in
    // g_originalSubmenus; their copies live under 旧メニュー.
    while (GetMenuItemCount(menu) > 0)
        RemoveMenu(menu, 0, MF_BYPOSITION);
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(newFile),
                topLabel(0, english ? L"File(&F)" : L"ファイル(&F)"));
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(newEdit),
                topLabel(1, english ? L"Edit(&D)" : L"編集(&D)"));
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(newView),
                topLabel(2, english ? L"View(&V)" : L"表示(&V)"));
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(newPhysics),
                topLabel(5, english ? L"Physics(&P)" : L"物理演算(&P)"));
    AppendMenuW(menu, MF_STRING | MF_RIGHTJUSTIFY, MDS_CMD_EXPORT_ALEMBIC, L"Alembic");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(g_scriptMenu),
                english ? L"Script" : L"スクリプト");
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(g_optionsMenu),
                english ? L"Options" : L"オプション");

    SetTimer(window, kAutosaveTimerId, 30000, nullptr);
    RefreshScriptMenu(*app);
    files::RefreshRecentMenu(*app);
    files::RefreshRecentModelsMenu(*app);
    SyncCustomMenuChecks(app);
    DrawMenuBar(window);

    if (!GetDlgItem(window, panel::kBoneDisableButton)) {
        HWND button = CreateWindowExW(
            0, L"BUTTON", english ? L"Bones off" : L"ボーン無効",
            WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | BS_PUSHLIKE,
            0, 0, 56, 18, window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(panel::kBoneDisableButton)),
            static_cast<HINSTANCE>(app->HInstance()), nullptr);
        if (button) {
            if (HWND ref = GetDlgItem(window, panel::kCopyFramesButton))
                SendMessageW(button, WM_SETFONT,
                             SendMessageW(ref, WM_GETFONT, 0, 0), TRUE);
        }
    }
    const struct {
        int id;
        const wchar_t* jp;
        const wchar_t* en;
    } kKeyButtons[] = {
        {panel::kDeleteRedundantKeysButton, L"不要キー削除", L"Redundant"},
        {panel::kThinKeysButton, L"キー間引き", L"Thin keys"},
    };
    for (const auto& spec : kKeyButtons) {
        if (GetDlgItem(window, spec.id))
            continue;
        HWND button = CreateWindowExW(
            0, L"BUTTON", english ? spec.en : spec.jp, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            0, 0, 68, 18, window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(spec.id)),
            static_cast<HINSTANCE>(app->HInstance()), nullptr);
        if (button) {
            if (HWND ref = GetDlgItem(window, panel::kCopyFramesButton))
                SendMessageW(button, WM_SETFONT, SendMessageW(ref, WM_GETFONT, 0, 0), TRUE);
        }
    }
    EnumChildWindows(window, DarkenChild, 0);
    InvalidateRect(window, nullptr, TRUE);
}

bool CameraPipEnabled() {
    return g_cameraPipEnabled;
}

int CameraPipPosition() {
    return g_pipPosition;
}

int CameraPipSizePercent() {
    return g_pipSizePercent;
}


// ---- key-thinning dialog (code-built modal) ----
struct ThinDialogState {
    HWND intervalEdit = nullptr;
    HWND boneCheck = nullptr;
    HWND morphCheck = nullptr;
    bool accepted = false;
    int interval = 1;
    bool bones = true;
    bool morphs = false;
};

LRESULT CALLBACK ThinDialogProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<ThinDialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_CREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        state = static_cast<ThinDialogState*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        const HINSTANCE instance = create->hInstance;
        CreateWindowExW(0, L"STATIC", L"何frameおきに削除（1 = 1つおき）",
                        WS_CHILD | WS_VISIBLE, 12, 12, 220, 18, hwnd, nullptr, instance, nullptr);
        state->intervalEdit = CreateWindowExW(
            WS_EX_CLIENTEDGE, L"EDIT", L"1",
            WS_CHILD | WS_VISIBLE | ES_NUMBER | ES_AUTOHSCROLL, 12, 34, 60, 22, hwnd, nullptr,
            instance, nullptr);
        state->boneCheck = CreateWindowExW(
            0, L"BUTTON", L"ボーン", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP, 12, 66,
            90, 20, hwnd, nullptr, instance, nullptr);
        SendMessageW(state->boneCheck, BM_SETCHECK, BST_CHECKED, 0);
        state->morphCheck = CreateWindowExW(
            0, L"BUTTON", L"モーフ", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP, 110, 66,
            90, 20, hwnd, nullptr, instance, nullptr);
        CreateWindowExW(0, L"BUTTON", L"実行",
                        WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON | WS_TABSTOP, 70, 100, 70, 26,
                        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDOK)), instance,
                        nullptr);
        CreateWindowExW(0, L"BUTTON", L"キャンセル",
                        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, 150, 100, 80, 26, hwnd,
                        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDCANCEL)), instance,
                        nullptr);
        SetFocus(state->intervalEdit);
        return 0;
    }
    if (message == WM_COMMAND && state) {
        if (LOWORD(wParam) == IDOK) {
            wchar_t text[32] = {};
            GetWindowTextW(state->intervalEdit, text, static_cast<int>(_countof(text)));
            state->interval = std::max(1, _wtoi(text));
            state->bones = SendMessageW(state->boneCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
            state->morphs = SendMessageW(state->morphCheck, BM_GETCHECK, 0, 0) == BST_CHECKED;
            state->accepted = state->bones || state->morphs;
            DestroyWindow(hwnd);
            return 0;
        }
        if (LOWORD(wParam) == IDCANCEL) {
            DestroyWindow(hwnd);
            return 0;
        }
    }
    if (message == WM_CLOSE) {
        DestroyWindow(hwnd);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool ShowThinDialog(MMDApp& app, ThinDialogState& state) {
    static bool registered = false;
    const HINSTANCE instance = static_cast<HINSTANCE>(app.HInstance());
    if (!registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = ThinDialogProc;
        wc.hInstance = instance;
        wc.lpszClassName = L"MdsThinKeysDialog";
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(IDC_ARROW));
        if (!RegisterClassW(&wc))
            return false;
        registered = true;
    }
    HWND parent = app.MainWindow();
    RECT parentRect{};
    GetWindowRect(parent, &parentRect);
    HWND dialog = CreateWindowExW(
        WS_EX_DLGMODALFRAME, L"MdsThinKeysDialog", L"キー間引き",
        WS_POPUP | WS_CAPTION | WS_SYSMENU, parentRect.left + 200, parentRect.top + 200, 256, 168,
        parent, nullptr, instance, &state);
    if (!dialog)
        return false;
    EnableWindow(parent, FALSE);
    ShowWindow(dialog, SW_SHOW);
    MSG msg{};
    while (IsWindow(dialog) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dialog, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(parent, TRUE);
    SetForegroundWindow(parent);
    return state.accepted;
}

void ReportDeletedKeys(MMDApp& app, int deleted, const wchar_t* title) {
    wchar_t text[128];
    swprintf_s(text, app.EnglishUI() ? L"%d keys were deleted." : L"%d 個のキーを削除しました。",
               deleted);
    MessageBoxW(app.MainWindow(), text, title, MB_OK | MB_TOPMOST);
}

bool HandleCustomMenuCommand(MMDApp* app, int id) {
    if (id == panel::kBoneDisableButton) {
        LoadFreezeSettings(*app);
        SetBoneAnimationDisabled(!BoneAnimationDisabled());
        if (BoneAnimationDisabled()) {
            if (BoneFreezePoseMode() == 1)
                ApplyInitialPose(*app);
            if (BoneFreezeCameraAuto())
                PlaceCameraAtFace(*app);
        } else {
            RestoreFreezeCamera(*app);
            // Resync every model to the current frame after the freeze.
            for (int slot = 0; slot < kModelSlotCount; ++slot)
                if (auto* model = app->ModelSlot(slot))
                    SeekModelFrame(*model, app->state.currentFrame,
                                   app->PlaybackPhysicsMode());
        }
        InvalidateRect(app->MainWindow(), nullptr, FALSE);
        return true;
    }
    if (id == MDS_CMD_FREEZE_POSE_CURRENT || id == MDS_CMD_FREEZE_POSE_INITIAL) {
        LoadFreezeSettings(*app);
        SetBoneFreezePoseMode(id - MDS_CMD_FREEZE_POSE_CURRENT);
        SaveFreezeSettings(*app);
        if (BoneAnimationDisabled() && BoneFreezePoseMode() == 1)
            ApplyInitialPose(*app);
        SyncCustomMenuChecks(app);
        InvalidateRect(app->MainWindow(), nullptr, FALSE);
        return true;
    }
    if (id == MDS_CMD_FREEZE_CAMERA_AUTO) {
        LoadFreezeSettings(*app);
        SetBoneFreezeCameraAuto(!BoneFreezeCameraAuto());
        SaveFreezeSettings(*app);
        if (BoneAnimationDisabled()) {
            if (BoneFreezeCameraAuto())
                PlaceCameraAtFace(*app);
            else
                RestoreFreezeCamera(*app);
        }
        SyncCustomMenuChecks(app);
        InvalidateRect(app->MainWindow(), nullptr, FALSE);
        return true;
    }
    if (id == panel::kDeleteRedundantKeysButton || id == panel::kThinKeysButton) {
        if (app->CameraMode())
            return true;
        auto* model = app->SelectedModel();
        if (!model)
            return true;
        int marked = 0;
        const wchar_t* title = id == panel::kDeleteRedundantKeysButton ? L"不要キー削除"
                                                                        : L"キー間引き";
        if (id == panel::kDeleteRedundantKeysButton) {
            marked = mdl::MarkRedundantModelKeys(*model);
        } else {
            ThinDialogState state;
            if (!ShowThinDialog(*app, state))
                return true;
            marked = mdl::MarkThinnedModelKeys(*model, state.interval, state.bones,
                                               state.morphs);
        }
        if (marked > 0) {
            DeleteMarkedKeyframes(app);
            app->SceneModified() = 1;
        }
        ReportDeletedKeys(*app, marked, title);
        InvalidateRect(app->MainWindow(), nullptr, FALSE);
        return true;
    }
    if (id >= MDS_CMD_PIP_POS_BOTTOM_RIGHT && id <= MDS_CMD_PIP_POS_LEFT_BAR) {
        LoadPipSettings(*app);
        g_pipPosition = id - MDS_CMD_PIP_POS_BOTTOM_RIGHT;
        SavePipSettings(*app);
        SyncCustomMenuChecks(app);
        InvalidateRect(app->MainWindow(), nullptr, FALSE);
        return true;
    }
    if (id >= MDS_CMD_PIP_SIZE_SMALL && id <= MDS_CMD_PIP_SIZE_LARGE) {
        LoadPipSettings(*app);
        static constexpr int kPercents[] = {20, 25, 40};
        g_pipSizePercent = kPercents[id - MDS_CMD_PIP_SIZE_SMALL];
        SavePipSettings(*app);
        SyncCustomMenuChecks(app);
        InvalidateRect(app->MainWindow(), nullptr, FALSE);
        return true;
    }
    if (id == MDS_CMD_TOGGLE_CAMERA_PIP) {
        g_cameraPipEnabled = !g_cameraPipEnabled;
        SyncCustomMenuChecks(app);
        InvalidateRect(app->MainWindow(), nullptr, FALSE);
        return true;
    }
    if (id >= MDS_CMD_BG_WHITE && id <= MDS_CMD_BG_BLACK) {
        SetBgMode(*app, id - MDS_CMD_BG_WHITE);
        return true;
    }
    if (id >= MDS_CMD_AUTOSAVE_OFF && id <= MDS_CMD_AUTOSAVE_30MIN) {
        static constexpr int kMinutes[] = {0, 1, 5, 10, 30};
        SetAutosaveMinutes(*app, kMinutes[id - MDS_CMD_AUTOSAVE_OFF]);
        return true;
    }
    if (id == MDS_CMD_SCRIPT_LOAD) {
        wchar_t path[MAX_PATH] = {};
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = app->MainWindow();
        dialog.lpstrFilter = L"Lua script (*.lua)\0*.lua\0All files (*.*)\0*.*\0";
        dialog.lpstrFile = path;
        dialog.nMaxFile = MAX_PATH;
        dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
        if (GetOpenFileNameW(&dialog))
            RunScriptPath(*app, path);
        return true;
    }
    if (id >= MDS_CMD_RECENT_SCRIPT_FIRST && id <= MDS_CMD_RECENT_SCRIPT_LAST) {
        LoadRecentScripts(*app);
        const std::size_t index = static_cast<std::size_t>(id - MDS_CMD_RECENT_SCRIPT_FIRST);
        if (index >= g_recentScripts.size())
            return true;
        const std::wstring path = g_recentScripts[index];
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
            g_recentScripts.erase(g_recentScripts.begin() + static_cast<std::ptrdiff_t>(index));
            SaveRecentScripts(*app);
            RefreshScriptMenu(*app);
            MessageBoxW(app->MainWindow(),
                        app->EnglishUI() ? L"The file no longer exists."
                                         : L"ファイルが見つかりません。",
                        app->EnglishUI() ? L"Script" : L"スクリプト", MB_OK | MB_TOPMOST);
            return true;
        }
        RunScriptPath(*app, path);
        return true;
    }
    return false;
}

} // namespace mikudancestudio
