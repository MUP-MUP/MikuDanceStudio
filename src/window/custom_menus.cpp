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
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <cstring>
#include <vector>

#include "file_dialog.hpp"
#include "mikudancestudio/menu_commands.h"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "panel_layout.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "../model/bone_position.hpp"
#include "key_action_buttons.hpp"
#include "morph_window.hpp"
#include "shortcut_dialog.hpp"
#include "settings_path.hpp"
#include "mikudancestudio/bone_overlay_settings.hpp"
#include "mikudancestudio/view_preset_fov.hpp"
#include "mikudancestudio/motion_files.hpp"

namespace mikudancestudio {
namespace {

HMENU g_scriptMenu = nullptr;
HMENU g_optionsMenu = nullptr;
HMENU g_bgMenu = nullptr; // ビュー背景色 (top level, left of 物理演算)
HMENU g_viewMenu = nullptr; // 表示 (rebuilt below; hosts カメラ小窓)
HMENU g_fileMenu = nullptr;
HMENU g_modelLocationMenu = nullptr; // ファイル > モデルの保存場所を開く
bool g_cameraPipEnabled = true; // default ON (button/menu toggle, session only)
int g_pipPosition = 5; // 0=右下 1=左下 2=右上 3=左上 4=右黒帯下 5=左黒帯下 6=左黒帯上 7=左黒帯中 8=右黒帯上 9=右黒帯中 (default 左黒帯・下)
int g_pipSizePercent = 0; // 0 = 黒帯幅に合わせる (default), else % of viewport width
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
    return SettingsFilePath(app.ExeDir(), name);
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

void SavePipSettings(MMDApp& app) {
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, DataPath(app, L"pip.txt").c_str(), L"wt") == 0 && stream) {
        // Third field is the settings version (2 = 左黒帯・下 +
        // 黒帯幅 default). Pre-version files have only two fields.
        fprintf(stream, "%d %d 3\n", g_pipPosition, g_pipSizePercent);
        fclose(stream);
    }
}

void LoadPipSettings(MMDApp& app) {
    if (g_pipLoaded)
        return;
    g_pipLoaded = true;
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, DataPath(app, L"pip.txt").c_str(), L"rt") == 0 && stream) {
        int pos = 0, size = 25, version = 0;
        const int fields = fscanf_s(stream, "%d %d %d", &pos, &size, &version);
        fclose(stream);
        if (fields >= 2 && version < 3) {
            // One-time migration: the old default (左黒帯・中, 25%) was
            // written to pip.txt as soon as any PiP option was touched,
            // so a pre-version file cannot be told apart from a
            // deliberate choice. Adopt the new default (左黒帯・下,
            // 黒帯幅に合わせる) once and stamp the version; choices
            // made from the menu afterwards are kept as-is.
            g_pipPosition = 5;
            g_pipSizePercent = 0;
            SavePipSettings(app);
            return;
        }
        if (fields >= 2) {
            if (pos >= 0 && pos <= 9)
                g_pipPosition = pos;
            if (size == 0 || size == 20 || size == 25 || size == 30 || size == 40)
                g_pipSizePercent = size;
        }
    }
}

// ---- camera-mode safe frame / crosshair (Data\safe_frame.txt) ----
bool g_safeEnabled = true;
int g_safePercent = 90;
int g_crosshairPx = 16;
bool g_safeLoaded = false;
constexpr int kSafePercents[] = {70, 80, 90, 95};
constexpr int kCrosshairSizes[] = {8, 16, 24, 32};

void LoadSafeSettings(MMDApp& app) {
    if (g_safeLoaded)
        return;
    g_safeLoaded = true;
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, DataPath(app, L"safe_frame.txt").c_str(), L"rt") == 0 && stream) {
        int enabled = 1, percent = 90, cross = 16;
        if (fscanf_s(stream, "%d %d %d", &enabled, &percent, &cross) >= 1) {
            g_safeEnabled = enabled != 0;
            for (int v : kSafePercents)
                if (v == percent)
                    g_safePercent = percent;
            for (int v : kCrosshairSizes)
                if (v == cross)
                    g_crosshairPx = cross;
        }
        fclose(stream);
    }
}

void SaveSafeSettings(MMDApp& app) {
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, DataPath(app, L"safe_frame.txt").c_str(), L"wt") == 0 && stream) {
        fprintf(stream, "%d %d %d\n", g_safeEnabled ? 1 : 0, g_safePercent, g_crosshairPx);
        fclose(stream);
    }
}

// ---- 表情確認 (face check) ----
// Toggle: snapshot the edit camera, lock onto the selected model's head
// bone (front, fixed distance; follow happens in SetupFrameWorldTransform).
// Toggle off restores the snapshot camera.
struct CameraSnapshot {
    bool valid = false;
    float pitch = 0, yaw = 0, roll = 0, offsetX = 0, offsetY = 0, distance = -45;
};
CameraSnapshot g_faceCamera;

int FindHeadBone(const mdl::ModelRecord& model) {
    for (std::uint32_t i = 0; i < model.boneCount; ++i) {
        const auto& bone = model.boneTable[i];
        if (!std::strcmp(bone.name, "\x93\xaa") || !std::strcmp(bone.nameEn, "head") ||
            !std::strcmp(bone.nameEn, "Head"))
            return static_cast<int>(i);
    }
    for (std::uint32_t i = 0; i < model.boneCount; ++i)
        if (!std::strcmp(model.boneTable[i].name, "\x8e\xf1"))
            return static_cast<int>(i);
    return model.centerBone;
}

void ToggleFaceCheck(MMDApp& app) {
    if (FaceCheckEnabled()) {
        SetFaceCheck(false, -1, -1);
        if (g_faceCamera.valid) {
            app.CameraPitch() = g_faceCamera.pitch;
            app.CameraYaw() = g_faceCamera.yaw;
            app.CameraRoll() = g_faceCamera.roll;
            app.ViewOffsetX() = g_faceCamera.offsetX;
            app.ViewOffsetY() = g_faceCamera.offsetY;
            app.CameraDistance() = g_faceCamera.distance;
            g_faceCamera.valid = false;
        }
    } else {
        auto* model = app.SelectedModel();
        if (!model || !model->boneTable || app.CameraMode())
            return;
        const int head = FindHeadBone(*model);
        if (head < 0 || static_cast<unsigned>(head) >= model->boneCount)
            return;
        g_faceCamera = {true, app.CameraPitch(), app.CameraYaw(), app.CameraRoll(),
                        app.ViewOffsetX(), app.ViewOffsetY(), app.CameraDistance()};
        app.CameraPitch() = app.CameraYaw() = app.CameraRoll() = 0.0f;
        app.ViewOffsetX() = app.ViewOffsetY() = 0.0f;
        app.CameraDistance() = -12.0f; // fixed face distance
        SetFaceCheck(true, app.SelectedModelSlot(), head);
    }
    SyncCustomMenuChecks(&app);
    PostViewRefresh(&app);
    InvalidateRect(app.MainWindow(), nullptr, FALSE);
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
    DarkenMenus(&app);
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
            (id >= MDS_CMD_RECENT_MODEL_FIRST && id <= MDS_CMD_RECENT_MODEL_LAST) ||
            (id >= MDS_CMD_RECENT_MOTION_FIRST && id <= MDS_CMD_RECENT_MOTION_LAST))
            return true;
    }
    return false;
}


// ---- auto-backup (Data\autosave.txt: interval minutes, 0 = off) ----
// A backup is skipped when nothing changed since the last backup or
// manual save. SceneModified() alone cannot tell: it is a boolean, a
// backup does not clear it (the project is still unsaved), and further
// edits while it is already 1 leave it 1. So the baseline is either
// "clean" (SceneModified()==0 observed: manual save / load, which also
// resets the interval timer) or a fingerprint of the document taken
// when the last backup was written; at the next due time the backup
// only runs if the fingerprint differs. The fingerprint is computed
// only when a backup is due, never on the 30 s timer tick itself.
int g_autosaveMinutes = -1; // loaded lazily; default 5
ULONGLONG g_lastBackupTick = 0; // last backup / skip check / observed save
constexpr UINT_PTR kAutosaveTimerId = 0xAB01;
bool g_backupBaselineValid = false; // fingerprint below is usable
bool g_backupBaselineClean = false; // baseline is a manual save / load
std::wstring g_backupBaselineProject;
std::uint64_t g_backupBaselineHash = 0;
bool g_lastSeenValid = false; // for detecting the save/load transition
bool g_lastSeenModified = false;
std::wstring g_lastSeenProject;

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

// FNV-1a fingerprint of the document content a PMM backup would hold:
// every model/accessory slot, all bone/morph/display keys, the global
// camera/light/shadow/gravity and accessory key tracks, plus the
// current (possibly unregistered) bone pose and morph values.
// Deliberately excluded: key selection flags, slot indices of keys
// (undo may reallocate identical keys elsewhere), the current frame
// and view/edit state -- changing only those does not force a backup,
// while any key/pose/model/accessory change does. A 64-bit hash
// collision would have to coincide with an otherwise unchanged
// document to skip a backup.
struct Fingerprint {
    std::uint64_t hash = 14695981039346656037ull;
    void Mix(const void* data, std::size_t size) {
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        for (std::size_t i = 0; i < size; ++i) {
            hash ^= bytes[i];
            hash *= 1099511628211ull;
        }
    }
    void U32(std::uint32_t value) { Mix(&value, sizeof(value)); }
    void I32(std::int32_t value) { Mix(&value, sizeof(value)); }
    void F32(float value) { Mix(&value, sizeof(value)); }
    void Tag(std::uint32_t value) { U32(0x9E3779B9u ^ value); }
    void CStr(const char* text, std::size_t capacity) {
        std::size_t size = 0;
        while (size < capacity && text[size] != '\0')
            ++size;
        Mix(text, size);
        Tag(0xC57u);
    }
    void WStr(const wchar_t* text, std::size_t capacity) {
        std::size_t size = 0;
        while (size < capacity && text[size] != L'\0')
            ++size;
        Mix(text, size * sizeof(wchar_t));
        Tag(0xA57u);
    }
};

template <class Key, class MixKey>
void MixKeyTrack(Fingerprint& print, const Key* keys, std::size_t capacity,
                 std::uint32_t root, MixKey mixKey) {
    print.Tag(root);
    if (!keys || root >= capacity) {
        print.Tag(0xE11u);
        return;
    }
    std::uint32_t count = 0;
    std::size_t visited = 0;
    for (std::uint32_t i = root; visited <= capacity; ++visited) {
        mixKey(print, keys[i]);
        ++count;
        const std::uint32_t next = keys[i].next;
        if (next == 0 || next >= capacity)
            break;
        i = next;
    }
    print.U32(count);
}

std::uint64_t DocumentFingerprint(MMDApp& app) {
    Fingerprint print;
    print.U32(app.state.blackBackgroundEnabled);
    print.U32(app.GroundShadowEnabled());
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        const auto* model = app.ModelSlot(slot);
        print.Tag(static_cast<std::uint32_t>(slot));
        if (!model) {
            print.Tag(0x0u);
            continue;
        }
        print.CStr(model->name, sizeof(model->name));
        print.CStr(model->nameEn, sizeof(model->nameEn));
        print.WStr(model->path, sizeof(model->path) / sizeof(model->path[0]));
        print.U32(model->boneCount);
        print.U32(model->morphCount);
        print.U32(model->ikChainCount);
        print.U32(model->boneOrderCount);
        print.U32(model->maxFrame);
        print.U32(model->comboSelIndex);
        print.U32(model->comboSelIndex2);
        print.U32(model->displayState);
        print.U32(model->additiveBlend);
        print.U32(model->shadowEnabled);
        print.U32(model->physicsMode);
        print.F32(model->edgeScale);
        // Undo cursors move on undoable edits even when the resulting
        // keys happen to be identical; including them only ever causes
        // an extra backup, never a missed one.
        print.U32(model->undoState[0]);
        print.U32(model->undoState[1]);
        if (model->boneTable) {
            for (std::uint32_t i = 0; i < model->boneCount; ++i) {
                const auto& bone = model->boneTable[i];
                for (float value : bone.trans)
                    print.F32(value);
                for (float value : bone.rotQuat)
                    print.F32(value);
            }
        }
        if (model->morphs) {
            for (std::uint32_t i = 0; i < model->morphCount; ++i)
                print.F32(model->morphs[i].value);
        }
        for (std::uint32_t bone = 0; bone < model->boneCount; ++bone) {
            MixKeyTrack(print, model->boneKeys, mdl::kBoneKeyCapacity, bone,
                        [](Fingerprint& p, const mdl::BoneKey& key) {
                            p.U32(key.frame);
                            p.Mix(key.interpolation, sizeof(key.interpolation));
                            for (float value : key.position)
                                p.F32(value);
                            for (float value : key.rotation)
                                p.F32(value);
                            p.U32(key.physicsDisabled);
                        });
        }
        for (std::uint32_t morph = 0; morph < model->morphCount; ++morph) {
            MixKeyTrack(print, model->morphKeys, mdl::kMorphKeyCapacity, morph,
                        [](Fingerprint& p, const mdl::MorphKey& key) {
                            p.U32(key.frame);
                            p.F32(key.value);
                        });
        }
        MixKeyTrack(print, model->displayKeys, mdl::kDisplayKeyCapacity, 0,
                    [model](Fingerprint& p, const mdl::DisplayKey& key) {
                        p.U32(key.frame);
                        p.U32(key.visible);
                        const std::uint32_t ikCount = std::min(model->ikChainCount, 100000u);
                        if (const auto* ik = mdl::IkStates(key))
                            p.Mix(ik, ikCount);
                        else
                            p.Tag(0x1Cu);
                        const std::uint32_t orderCount =
                            std::min(model->boneOrderCount, 100000u);
                        if (const auto* selectors = mdl::SelectorStates(key)) {
                            for (std::uint32_t i = 0; i < orderCount; ++i) {
                                p.I32(selectors[i].modelIndex);
                                p.I32(selectors[i].boneIndex);
                            }
                        } else {
                            p.Tag(0x5Eu);
                        }
                    });
    }
    MixKeyTrack(print, app.CameraKeys(), mdl::kTimelineKeyCapacity, 0,
                [](Fingerprint& p, const mdl::CameraKey& key) {
                    p.U32(key.frame);
                    p.F32(key.distance);
                    for (float value : key.eye)
                        p.F32(value);
                    for (float value : key.target)
                        p.F32(value);
                    p.Mix(key.interpolation, sizeof(key.interpolation));
                    p.U32(key.perspective);
                    p.I32(key.fov);
                    p.I32(key.parentModel);
                    p.I32(key.parentBone);
                });
    MixKeyTrack(print, app.LightKeys(), mdl::kTimelineKeyCapacity, 0,
                [](Fingerprint& p, const mdl::LightKey& key) {
                    p.U32(key.frame);
                    for (float value : key.direction)
                        p.F32(value);
                    for (float value : key.color)
                        p.F32(value);
                });
    MixKeyTrack(print, app.ShadowKeys(), mdl::kTimelineKeyCapacity, 0,
                [](Fingerprint& p, const mdl::SelfShadowKey& key) {
                    p.U32(key.frame);
                    p.U32(key.mode);
                    p.F32(key.distance);
                });
    MixKeyTrack(print, app.GravityKeys(), mdl::kTimelineKeyCapacity, 0,
                [](Fingerprint& p, const mdl::GravityKey& key) {
                    p.U32(key.frame);
                    p.F32(key.acceleration);
                    for (float value : key.direction)
                        p.F32(value);
                    p.I32(key.noise);
                    p.U32(key.noiseEnabled);
                });
    for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot) {
        const auto* accessory = app.AccessorySlot(slot);
        print.Tag(0xACC000u + static_cast<std::uint32_t>(slot));
        if (!accessory) {
            print.Tag(0x0u);
            continue;
        }
        print.CStr(accessory->name, sizeof(accessory->name));
        print.WStr(accessory->sourcePath,
                   sizeof(accessory->sourcePath) / sizeof(accessory->sourcePath[0]));
        print.U32(accessory->visible);
        for (float value : accessory->position)
            print.F32(value);
        for (float value : accessory->rotation)
            print.F32(value);
        print.F32(accessory->scale);
        print.I32(accessory->parentModel);
        print.I32(accessory->parentBone);
        print.U32(accessory->shadowEnabled);
        print.U32(accessory->order);
        print.U32(accessory->additiveBlend);
        print.F32(accessory->opacity);
        MixKeyTrack(print, app.AccessoryKeys(slot), mdl::kTimelineKeyCapacity, 0,
                    [](Fingerprint& p, const mdl::AccessoryKey& key) {
                        p.U32(key.frame);
                        p.U32(key.visible);
                        p.U32(key.shadowEnabled);
                        p.I32(key.parentModel);
                        p.I32(key.parentBone);
                        for (float value : key.position)
                            p.F32(value);
                        for (float value : key.rotation)
                            p.F32(value);
                        p.F32(key.scale);
                        p.F32(key.opacity);
                    });
    }
    return print.hash;
}

} // namespace

void TickAutoBackup(MMDApp* app) {
    if (!app)
        return;
    const int minutes = LoadAutosaveMinutes(*app);
    if (minutes <= 0)
        return;
    const ULONGLONG now = GetTickCount64();
    const wchar_t* projectName = app->EnvFileName();
    const std::wstring project = projectName ? projectName : L"";
    const bool modified = app->SceneModified() != 0;

    // Manual save / load detection: SaveSceneFile and LoadSceneFile
    // clear SceneModified(), so a dirty->clean transition (or a new
    // clean project path) observed on this 30 s tick resets both the
    // interval timer and the baseline. Edits made and saved again
    // between ticks are not observed; the fingerprint check below
    // still backs up then, just possibly earlier than one interval
    // after that save.
    if (!project.empty() && !modified &&
        (!g_lastSeenValid || g_lastSeenModified || g_lastSeenProject != project)) {
        g_lastBackupTick = now;
        g_backupBaselineValid = false;
        g_backupBaselineClean = true;
        g_backupBaselineProject = project;
    }
    g_lastSeenValid = true;
    g_lastSeenModified = modified;
    g_lastSeenProject = project;

    if (project.empty()) {
        g_backupBaselineValid = false;
        g_backupBaselineClean = false;
        g_backupBaselineProject.clear();
        return;
    }
    if (g_lastBackupTick == 0) {
        g_lastBackupTick = now;
        return;
    }
    if (now - g_lastBackupTick < static_cast<ULONGLONG>(minutes) * 60000ull)
        return;
    // Never while playing/recording: retry on the next timer tick.
    if (app->PlaybackActive() || app->RecordingWindow())
        return;
    if (!modified) {
        // No flagged change since the manual save / load: skip, and
        // re-check after another interval instead of every tick.
        g_lastBackupTick = now;
        g_backupBaselineValid = false;
        g_backupBaselineClean = true;
        g_backupBaselineProject = project;
        return;
    }
    const std::uint64_t fingerprint = DocumentFingerprint(*app);
    if (g_backupBaselineValid && g_backupBaselineProject == project &&
        fingerprint == g_backupBaselineHash) {
        // Unchanged since the last backup (SceneModified() stays set
        // after a backup, so this is the common idle case): skip.
        g_lastBackupTick = now;
        return;
    }
    g_lastBackupTick = now;
    const std::size_t slash = project.find_last_of(L"\\/");
    if (slash == std::wstring::npos)
        return;
    const std::wstring dir = project.substr(0, slash);
    std::wstring stem = project.substr(slash + 1);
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
    if (SaveSceneBackup(*app, backup.c_str())) {
        PruneBackups(backupDir, stem);
        g_backupBaselineValid = true;
        g_backupBaselineClean = false;
        g_backupBaselineProject = project;
        g_backupBaselineHash = fingerprint;
    } else {
        // No backup was written, so do not let the next due check
        // skip as "unchanged"; retry after another interval.
        g_backupBaselineValid = false;
        g_backupBaselineClean = false;
    }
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


// ---- dark owner-draw menus -------------------------------------------
// SetMenuInfo(MIM_BACKGROUND) alone would leave the system (black)
// menu text on charcoal, so every item of the bar and its popups is
// converted to MFT_OWNERDRAW and painted here: charcoal background,
// light text, teal selection/check marks. The label is captured into
// dwItemData at conversion time, so callers must not rely on
// GetMenuString afterwards (none do: state sync uses IDs only).
// MFT_RIGHTJUSTIFY / MFT_RADIOCHECK / MFT_SEPARATOR are preserved, so
// the right-justified Alembic | スクリプト | オプション group and
// radio/check states keep working; CheckMenuItem etc. are unaffected.
struct DarkMenuItem {
    std::uint32_t magic = 0x4D44534Bu; // "MDSK"
    std::wstring text;
    bool topLevel = false;
    bool separator = false;
    bool radioCheck = false;
    bool hasSubmenu = false;
};
std::vector<std::unique_ptr<DarkMenuItem>> g_darkMenuItems;
constexpr COLORREF kMenuBg = RGB(0x2B, 0x2B, 0x2E);
constexpr COLORREF kMenuSurface = RGB(0x3A, 0x3A, 0x3E);
constexpr COLORREF kMenuText = RGB(0xE8, 0xE8, 0xEA);
constexpr COLORREF kMenuDisabled = RGB(0x77, 0x77, 0x7C);
constexpr COLORREF kMenuAccent = RGB(0x14, 0xB8, 0xA6);
constexpr COLORREF kMenuSelected = RGB(0x0F, 0x76, 0x6E);
constexpr COLORREF kMenuSeparator = RGB(0x4A, 0x4A, 0x50);

HFONT MenuFont(bool bold) {
    static HFONT font = nullptr;
    static HFONT boldFont = nullptr;
    HFONT& slot = bold ? boldFont : font;
    if (!slot) {
        NONCLIENTMETRICSW metrics{};
        metrics.cbSize = sizeof(metrics);
        if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0)) {
            if (bold)
                metrics.lfMenuFont.lfWeight = FW_BOLD;
            slot = CreateFontIndirectW(&metrics.lfMenuFont);
        }
        if (!slot)
            slot = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
    }
    return slot;
}

// "&F" -> "F" for measuring; "&&" (escaped, e.g. in file names) -> "&".
std::wstring StripMnemonics(const std::wstring& text) {
    std::wstring out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'&' && i + 1 < text.size()) {
            if (text[i + 1] == L'&') {
                out += L'&';
                ++i;
            }
            continue;
        }
        out += text[i];
    }
    return out;
}

void DarkenMenuTree(HMENU menu, bool topLevel) {
    if (!menu)
        return;
    static HBRUSH background = CreateSolidBrush(kMenuBg);
    MENUINFO menuInfo{};
    menuInfo.cbSize = sizeof(menuInfo);
    menuInfo.fMask = MIM_BACKGROUND;
    menuInfo.hbrBack = background;
    SetMenuInfo(menu, &menuInfo);

    const int count = GetMenuItemCount(menu);
    for (int i = 0; i < count; ++i) {
        MENUITEMINFOW info{};
        info.cbSize = sizeof(info);
        info.fMask = MIIM_FTYPE | MIIM_SUBMENU | MIIM_DATA;
        if (!GetMenuItemInfoW(menu, static_cast<UINT>(i), TRUE, &info))
            continue;
        if (info.hSubMenu)
            DarkenMenuTree(info.hSubMenu, false);
        if (info.fType & MFT_OWNERDRAW)
            continue; // already converted (dynamic-menu refresh)
        wchar_t text[512] = {};
        MENUITEMINFOW textInfo{};
        textInfo.cbSize = sizeof(textInfo);
        textInfo.fMask = MIIM_STRING;
        textInfo.dwTypeData = text;
        textInfo.cch = static_cast<UINT>(_countof(text));
        GetMenuItemInfoW(menu, static_cast<UINT>(i), TRUE, &textInfo);

        auto item = std::make_unique<DarkMenuItem>();
        item->text = text;
        item->topLevel = topLevel;
        item->separator = (info.fType & MFT_SEPARATOR) != 0;
        item->radioCheck = (info.fType & MFT_RADIOCHECK) != 0;
        item->hasSubmenu = info.hSubMenu != nullptr;

        MENUITEMINFOW convert{};
        convert.cbSize = sizeof(convert);
        convert.fMask = MIIM_FTYPE | MIIM_DATA;
        convert.fType = (info.fType & (MFT_SEPARATOR | MFT_RIGHTJUSTIFY | MFT_RADIOCHECK |
                                       MFT_MENUBARBREAK | MFT_MENUBREAK)) |
                        MFT_OWNERDRAW;
        convert.dwItemData = reinterpret_cast<ULONG_PTR>(item.get());
        if (SetMenuItemInfoW(menu, static_cast<UINT>(i), TRUE, &convert))
            g_darkMenuItems.push_back(std::move(item));
    }
}

DarkMenuItem* DarkItemFromData(ULONG_PTR data) {
    auto* item = reinterpret_cast<DarkMenuItem*>(data);
    return item && item->magic == 0x4D44534Bu ? item : nullptr;
}

} // namespace

void DarkenMenus(MMDApp* app) {
    if (!app || !app->MainWindow())
        return;
    DarkenMenuTree(GetMenu(app->MainWindow()), true);
    DrawMenuBar(app->MainWindow());
}

bool HandleDarkMenuMeasureItem(void* measureItemStruct) {
    auto* measure = static_cast<MEASUREITEMSTRUCT*>(measureItemStruct);
    if (!measure || measure->CtlType != ODT_MENU)
        return false;
    DarkMenuItem* item = DarkItemFromData(measure->itemData);
    if (!item)
        return false;
    if (item->separator) {
        measure->itemWidth = 10;
        measure->itemHeight = 7;
        return true;
    }
    HDC dc = GetDC(nullptr);
    HGDIOBJ oldFont = SelectObject(dc, MenuFont(false));
    const std::wstring plain = StripMnemonics(item->text);
    const std::size_t tab = plain.find(L'\t');
    SIZE mainSize{};
    GetTextExtentPoint32W(dc, plain.c_str(),
                          static_cast<int>(tab == std::wstring::npos ? plain.size() : tab),
                          &mainSize);
    int width = mainSize.cx;
    if (tab != std::wstring::npos) {
        SIZE accelSize{};
        GetTextExtentPoint32W(dc, plain.c_str() + tab + 1,
                              static_cast<int>(plain.size() - tab - 1), &accelSize);
        width += 24 + accelSize.cx;
    }
    SelectObject(dc, oldFont);
    ReleaseDC(nullptr, dc);
    if (item->topLevel) {
        measure->itemWidth = static_cast<UINT>(width + 18);
        measure->itemHeight = static_cast<UINT>(mainSize.cy + 6);
    } else {
        // Check-mark gutter + label/accelerator + submenu-arrow space.
        measure->itemWidth = static_cast<UINT>(28 + width + 28);
        measure->itemHeight = static_cast<UINT>(std::max<LONG>(mainSize.cy + 8, 20));
    }
    return true;
}

bool HandleDarkMenuDrawItem(void* drawItemStruct) {
    auto* draw = static_cast<DRAWITEMSTRUCT*>(drawItemStruct);
    if (!draw || draw->CtlType != ODT_MENU)
        return false;
    DarkMenuItem* item = DarkItemFromData(draw->itemData);
    if (!item)
        return false;
    HDC dc = draw->hDC;
    const RECT rect = draw->rcItem;
    const bool selected = (draw->itemState & ODS_SELECTED) != 0;
    const bool hot = (draw->itemState & ODS_HOTLIGHT) != 0;
    const bool disabled = (draw->itemState & (ODS_GRAYED | ODS_DISABLED)) != 0;
    const bool checked = (draw->itemState & ODS_CHECKED) != 0;

    const COLORREF background =
        selected && !item->topLevel ? kMenuSelected
        : (selected || hot)         ? kMenuSurface
                                    : kMenuBg;
    {
        HBRUSH brush = CreateSolidBrush(background);
        FillRect(dc, &rect, brush);
        DeleteObject(brush);
    }
    if (item->separator) {
        HPEN pen = CreatePen(PS_SOLID, 1, kMenuSeparator);
        HGDIOBJ oldPen = SelectObject(dc, pen);
        const int y = (rect.top + rect.bottom) / 2;
        MoveToEx(dc, rect.left + 4, y, nullptr);
        LineTo(dc, rect.right - 4, y);
        SelectObject(dc, oldPen);
        DeleteObject(pen);
        return true;
    }

    const COLORREF textColor = disabled ? kMenuDisabled : kMenuText;
    HGDIOBJ oldFont =
        SelectObject(dc, MenuFont((draw->itemState & ODS_DEFAULT) != 0));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, textColor);

    if (!item->topLevel && checked) {
        SetTextColor(dc, selected ? RGB(0xFF, 0xFF, 0xFF) : kMenuAccent);
        RECT gutter{rect.left, rect.top, rect.left + 28, rect.bottom};
        DrawTextW(dc, item->radioCheck ? L"●" : L"✓", -1, &gutter,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        SetTextColor(dc, textColor);
    }

    // Mnemonic underlines only while Alt is held (ODS_NOACCEL clear);
    // DrawTextW renders "&x" underlined and "&&" as a single "&".
    const bool noAccel = (draw->itemState & ODS_NOACCEL) != 0;
    const std::wstring display = noAccel ? StripMnemonics(item->text) : item->text;
    const UINT prefixFlag = noAccel ? DT_NOPREFIX : 0;
    const std::size_t tab = display.find(L'\t');
    const std::wstring label =
        tab == std::wstring::npos ? display : display.substr(0, tab);
    RECT labelRect = rect;
    if (item->topLevel) {
        DrawTextW(dc, label.c_str(), -1, &labelRect,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE | prefixFlag);
    } else {
        labelRect.left += 28;
        labelRect.right -= 24;
        DrawTextW(dc, label.c_str(), -1, &labelRect,
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | prefixFlag);
        if (tab != std::wstring::npos) {
            RECT accelRect = rect;
            accelRect.right -= item->hasSubmenu ? 24 : 12;
            DrawTextW(dc, display.c_str() + tab + 1, -1, &accelRect,
                      DT_RIGHT | DT_VCENTER | DT_SINGLELINE | prefixFlag);
        }
        if (item->hasSubmenu) {
            // Windows draws its own (black) submenu arrow after
            // owner-draw. Draw a white one, then exclude the arrow
            // area from the DC clip so the system arrow is clipped
            // away instead of doubling / staying black on charcoal.
            const int cx = rect.right - 12;
            const int cy = (rect.top + rect.bottom) / 2;
            POINT tri[3] = {{cx - 3, cy - 4}, {cx - 3, cy + 4}, {cx + 2, cy}};
            HBRUSH brush = CreateSolidBrush(
                disabled ? kMenuDisabled : RGB(0xFF, 0xFF, 0xFF));
            HPEN pen = CreatePen(PS_SOLID, 1,
                                 disabled ? kMenuDisabled : RGB(0xFF, 0xFF, 0xFF));
            HGDIOBJ oldBrush = SelectObject(dc, brush);
            HGDIOBJ oldPen = SelectObject(dc, pen);
            Polygon(dc, tri, 3);
            SelectObject(dc, oldBrush);
            SelectObject(dc, oldPen);
            DeleteObject(brush);
            DeleteObject(pen);
            ExcludeClipRect(dc, rect.right - 20, rect.top, rect.right,
                            rect.bottom);
        }
    }
    SelectObject(dc, oldFont);
    return true;
}

namespace {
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

void RefreshModelLocationMenu(MMDApp* app);
void SyncCustomMenuChecks(MMDApp* app) {
    RefreshModelLocationMenu(app);
    if (g_fileMenu) {
        EnableMenuItem(g_fileMenu, MDS_CMD_OPEN_PROJECT_LOCATION,
                       MF_BYCOMMAND | (*app->EnvFileName() ? MF_ENABLED : MF_GRAYED));
        DarkenMenus(app); // convert rebuilt model-location items
    }
    if (g_oldMenuCopy) {
        if (HMENU menu = GetMenu(app->MainWindow())) {
            std::map<UINT, UINT> states;
            CollectMenuStates(menu, states, g_oldMenuCopy);
            ApplyMenuStates(g_oldMenuCopy, states);
        }
    }
    if (HWND button = GetDlgItem(app->MainWindow(), panel::kFaceCheckButton))
        SendMessageW(button, BM_SETCHECK,
                     FaceCheckEnabled() ? BST_CHECKED : BST_UNCHECKED, 0);
    if (HWND button = GetDlgItem(app->MainWindow(), panel::kCameraPipButton))
        SendMessageW(button, BM_SETCHECK,
                     g_cameraPipEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    if (HWND button = GetDlgItem(app->MainWindow(), panel::kCenterPlayButton))
        SendMessageW(button, BM_SETCHECK,
                     app->PlaybackActive() ? BST_CHECKED : BST_UNCHECKED, 0);
    if (g_viewMenu) {
        CheckMenuItem(g_viewMenu, MDS_CMD_TOGGLE_CAMERA_PIP,
                      MF_BYCOMMAND | (g_cameraPipEnabled ? MF_CHECKED : MF_UNCHECKED));
    }
    if (g_bgMenu) {
        const int mode = LoadBgMode(*app);
        CheckMenuRadioItem(g_bgMenu, MDS_CMD_BG_WHITE, MDS_CMD_BG_BLACK,
                           MDS_CMD_BG_WHITE + static_cast<UINT>(mode), MF_BYCOMMAND);
    }
    if (g_optionsMenu) {
        const int minutes = LoadAutosaveMinutes(*app);
        const UINT autosaveId = minutes == 0    ? MDS_CMD_AUTOSAVE_OFF
                                : minutes == 1  ? MDS_CMD_AUTOSAVE_1MIN
                                : minutes == 10 ? MDS_CMD_AUTOSAVE_10MIN
                                : minutes == 30 ? MDS_CMD_AUTOSAVE_30MIN
                                                : MDS_CMD_AUTOSAVE_5MIN;
        CheckMenuRadioItem(g_optionsMenu, MDS_CMD_AUTOSAVE_OFF, MDS_CMD_AUTOSAVE_30MIN,
                           autosaveId, MF_BYCOMMAND);
        LoadPipSettings(*app);
        {
            static constexpr UINT kPipPosIds[] = {
                MDS_CMD_PIP_POS_BOTTOM_RIGHT, MDS_CMD_PIP_POS_BOTTOM_LEFT,
                MDS_CMD_PIP_POS_TOP_RIGHT,    MDS_CMD_PIP_POS_TOP_LEFT,
                MDS_CMD_PIP_POS_RIGHT_BAR,    MDS_CMD_PIP_POS_LEFT_BAR,
                MDS_CMD_PIP_POS_LEFT_BAR_TOP, MDS_CMD_PIP_POS_LEFT_BAR_MID,
                MDS_CMD_PIP_POS_RIGHT_BAR_TOP, MDS_CMD_PIP_POS_RIGHT_BAR_MID};
            for (int i = 0; i < 10; ++i)
                CheckMenuItem(g_optionsMenu, kPipPosIds[i],
                              MF_BYCOMMAND | (i == g_pipPosition ? MF_CHECKED : MF_UNCHECKED));
        }
        CheckMenuRadioItem(g_optionsMenu, MDS_CMD_MORPH_DOCK_RIGHT_BAR,
                           MDS_CMD_MORPH_FLOATING,
                           MorphWindowDocked(*app) ? MDS_CMD_MORPH_DOCK_RIGHT_BAR
                                                    : MDS_CMD_MORPH_FLOATING,
                           MF_BYCOMMAND);
        const UINT pipSizeId = g_pipSizePercent == 0    ? MDS_CMD_PIP_SIZE_BAR_WIDTH
                               : g_pipSizePercent <= 20 ? MDS_CMD_PIP_SIZE_SMALL
                               : g_pipSizePercent >= 40 ? MDS_CMD_PIP_SIZE_LARGE
                                                        : MDS_CMD_PIP_SIZE_MEDIUM;
        for (UINT id : {MDS_CMD_PIP_SIZE_BAR_WIDTH, MDS_CMD_PIP_SIZE_SMALL,
                        MDS_CMD_PIP_SIZE_MEDIUM, MDS_CMD_PIP_SIZE_LARGE})
            CheckMenuItem(g_optionsMenu, id,
                          MF_BYCOMMAND | (id == pipSizeId ? MF_CHECKED : MF_UNCHECKED));
        CheckMenuItem(g_optionsMenu, MDS_CMD_MORPH_WINDOW_TOGGLE,
                      MF_BYCOMMAND | (MorphWindowEnabled(*app) ? MF_CHECKED : MF_UNCHECKED));
        LoadSafeSettings(*app);
        CheckMenuItem(g_optionsMenu, MDS_CMD_SAFE_FRAME_TOGGLE,
                      MF_BYCOMMAND | (g_safeEnabled ? MF_CHECKED : MF_UNCHECKED));
        for (int i = 0; i < 4; ++i) {
            CheckMenuItem(g_optionsMenu, MDS_CMD_SAFE_FRAME_SIZE_FIRST + i,
                          MF_BYCOMMAND | (kSafePercents[i] == g_safePercent ? MF_CHECKED
                                                                             : MF_UNCHECKED));
            CheckMenuItem(g_optionsMenu, MDS_CMD_CROSSHAIR_SIZE_FIRST + i,
                          MF_BYCOMMAND | (kCrosshairSizes[i] == g_crosshairPx ? MF_CHECKED
                                                                               : MF_UNCHECKED));
        }
        CheckMenuItem(g_optionsMenu, MDS_CMD_FACE_CHECK_TOGGLE,
                      MF_BYCOMMAND | (FaceCheckEnabled() ? MF_CHECKED : MF_UNCHECKED));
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
    AppendMenuW(newView, MF_STRING, MDS_CMD_MORPH_WINDOW,
                english ? L"Morph window" : L"表情モーフウィンドウ");
    g_viewMenu = newView;
    HMENU newPhysics = BuildMenuFromIds(items, kPhysicsIds, _countof(kPhysicsIds));
    // Increment and Save directly under 名前を付けて保存 (208).
    for (int i = 0; i < GetMenuItemCount(newFile); ++i) {
        if (GetMenuItemID(newFile, i) == MDS_CMD_SAVE_PROJECT_AS) {
            InsertMenuW(newFile, static_cast<UINT>(i + 1), MF_BYPOSITION | MF_STRING,
                        MDS_CMD_INCREMENT_AND_SAVE,
                        english ? L"Increment and Save" : L"連番で保存（Increment and Save）");
            InsertMenuW(newFile, static_cast<UINT>(i + 2), MF_BYPOSITION | MF_SEPARATOR,
                        0, nullptr);
            InsertMenuW(newFile, static_cast<UINT>(i + 3), MF_BYPOSITION | MF_STRING,
                        MDS_CMD_OPEN_PROJECT_LOCATION,
                        english ? L"Open project file location"
                                : L"プロジェクトファイルの保存場所を開く");
            g_modelLocationMenu = CreatePopupMenu();
            InsertMenuW(newFile, static_cast<UINT>(i + 4), MF_BYPOSITION | MF_POPUP,
                        reinterpret_cast<UINT_PTR>(g_modelLocationMenu),
                        english ? L"Open model file location"
                                : L"モデルの保存場所を開く");
            break;
        }
    }
    // モーション読込（リターゲット） directly under モーションデータ読込 (209).
    for (int i = 0; i < GetMenuItemCount(newFile); ++i) {
        if (GetMenuItemID(newFile, i) == MDS_CMD_LOAD_MOTION) {
            InsertMenuW(newFile, static_cast<UINT>(i + 1), MF_BYPOSITION | MF_STRING,
                        MDS_CMD_LOAD_MOTION_RETARGET,
                        english ? L"Load motion (retarget)" : L"モーション読込（リターゲット）");
            break;
        }
    }
    // 位置・角度初期化 under the existing rotation reset (302).
    for (int i = 0; i < GetMenuItemCount(newEdit); ++i) {
        if (GetMenuItemID(newEdit, i) == MDS_CMD_RESET_BONE_CAMERA_ROTATION) {
            InsertMenuW(newEdit, static_cast<UINT>(i + 1), MF_BYPOSITION | MF_STRING,
                        MDS_CMD_RESET_POSITION_ROTATION,
                        english ? L"Reset position && rotation" : L"選択ボーン／カメラの位置・角度初期化");
            break;
        }
    }

    g_fileMenu = newFile;
    g_scriptMenu = CreatePopupMenu();
    g_optionsMenu = CreatePopupMenu();
    // オプション: 設定 (dialog; replaces バージョン情報), ビュー背景色, ...,
    // 旧メニュー. バージョン情報 remains reachable via 旧メニュー.
    AppendMenuW(g_optionsMenu, MF_STRING, MDS_CMD_SETTINGS,
                english ? L"Settings" : L"設定");
    HMENU bgMenu = CreatePopupMenu();
    g_bgMenu = bgMenu;
    AppendMenuW(bgMenu, MF_STRING, MDS_CMD_BG_WHITE, english ? L"White" : L"白");
    AppendMenuW(bgMenu, MF_STRING, MDS_CMD_BG_GRAY, english ? L"Gray" : L"グレー");
    AppendMenuW(bgMenu, MF_STRING, MDS_CMD_BG_DARK_GRAY, english ? L"Dark gray" : L"ダークグレー");
    AppendMenuW(bgMenu, MF_STRING, MDS_CMD_BG_BLACK, english ? L"Black" : L"黒");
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
    AppendMenuW(pipPosMenu, MF_STRING, MDS_CMD_PIP_POS_LEFT_BAR_TOP, english ? L"Left bar top" : L"左黒帯・上");
    AppendMenuW(pipPosMenu, MF_STRING, MDS_CMD_PIP_POS_LEFT_BAR_MID, english ? L"Left bar middle" : L"左黒帯・中");
    AppendMenuW(pipPosMenu, MF_STRING, MDS_CMD_PIP_POS_LEFT_BAR, english ? L"Left bar bottom" : L"左黒帯・下");
    AppendMenuW(pipPosMenu, MF_STRING, MDS_CMD_PIP_POS_RIGHT_BAR_TOP, english ? L"Right bar top" : L"右黒帯・上");
    AppendMenuW(pipPosMenu, MF_STRING, MDS_CMD_PIP_POS_RIGHT_BAR_MID, english ? L"Right bar middle" : L"右黒帯・中");
    AppendMenuW(pipPosMenu, MF_STRING, MDS_CMD_PIP_POS_RIGHT_BAR, english ? L"Right bar bottom" : L"右黒帯・下");
    AppendMenuW(pipMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(pipPosMenu),
                english ? L"Position" : L"位置");
    HMENU pipSizeMenu = CreatePopupMenu();
    AppendMenuW(pipSizeMenu, MF_STRING, MDS_CMD_PIP_SIZE_BAR_WIDTH,
                english ? L"Fit black-bar width" : L"黒帯幅に合わせる");
    AppendMenuW(pipSizeMenu, MF_STRING, MDS_CMD_PIP_SIZE_SMALL, english ? L"Small (20%)" : L"小（20%）");
    AppendMenuW(pipSizeMenu, MF_STRING, MDS_CMD_PIP_SIZE_MEDIUM, english ? L"Medium (25%)" : L"中（25%）");
    AppendMenuW(pipSizeMenu, MF_STRING, MDS_CMD_PIP_SIZE_LARGE, english ? L"Large (40%)" : L"大（40%）");
    AppendMenuW(pipMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(pipSizeMenu),
                english ? L"Size" : L"サイズ");
    AppendMenuW(g_optionsMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(pipMenu),
                english ? L"Camera PiP" : L"カメラ小窓");
    HMENU morphMenu = CreatePopupMenu();
    AppendMenuW(morphMenu, MF_STRING, MDS_CMD_MORPH_WINDOW_TOGGLE,
                english ? L"Show morph window" : L"モーフ窓を表示");
    AppendMenuW(morphMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(morphMenu, MF_STRING, MDS_CMD_MORPH_DOCK_RIGHT_BAR,
                english ? L"Dock in right black bar" : L"右黒帯にドック");
    AppendMenuW(morphMenu, MF_STRING, MDS_CMD_MORPH_FLOATING,
                english ? L"Floating window" : L"切り離し（フローティング）");
    AppendMenuW(g_optionsMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(morphMenu),
                english ? L"Morph window" : L"モーフ窓");
    LoadSafeSettings(*app);
    HMENU safeMenu = CreatePopupMenu();
    AppendMenuW(safeMenu, MF_STRING, MDS_CMD_SAFE_FRAME_TOGGLE,
                english ? L"Show safe frame && crosshair" : L"セーフフレームと十字を表示");
    HMENU safeSizeMenu = CreatePopupMenu();
    for (int i = 0; i < 4; ++i) {
        wchar_t label[32];
        swprintf_s(label, L"%d%%", kSafePercents[i]);
        AppendMenuW(safeSizeMenu, MF_STRING, MDS_CMD_SAFE_FRAME_SIZE_FIRST + i, label);
    }
    AppendMenuW(safeMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(safeSizeMenu),
                english ? L"Safe frame size" : L"セーフフレームのサイズ");
    HMENU crossMenu = CreatePopupMenu();
    for (int i = 0; i < 4; ++i) {
        wchar_t label[32];
        swprintf_s(label, L"%d px", kCrosshairSizes[i]);
        AppendMenuW(crossMenu, MF_STRING, MDS_CMD_CROSSHAIR_SIZE_FIRST + i, label);
    }
    AppendMenuW(safeMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(crossMenu),
                english ? L"Crosshair size" : L"クロスヘアのサイズ");
    AppendMenuW(g_optionsMenu, MF_POPUP, reinterpret_cast<UINT_PTR>(safeMenu),
                english ? L"Camera mode display" : L"カメラモード表示");
    AppendMenuW(g_optionsMenu, MF_STRING, MDS_CMD_SHORTCUT_SETTINGS,
                english ? L"Shortcut settings" : L"ショートカット設定");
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
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(bgMenu),
                english ? L"Viewport background" : L"ビュー背景色");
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
    files::RefreshRecentMotionsMenu(*app);
    SyncCustomMenuChecks(app);
    DarkenMenus(app); // dark owner-draw bar + popups (also DrawMenuBar)

    if (!GetDlgItem(window, panel::kFaceCheckButton)) {
        HWND button = CreateWindowExW(
            0, L"BUTTON", english ? L"Face check" : L"表情確認",
            WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | BS_PUSHLIKE,
            0, 0, 68, 18, window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(panel::kFaceCheckButton)),
            static_cast<HINSTANCE>(app->HInstance()), nullptr);
        if (button) {
            if (HWND ref = GetDlgItem(window, panel::kCopyFramesButton))
                SendMessageW(button, WM_SETFONT,
                             SendMessageW(ref, WM_GETFONT, 0, 0), TRUE);
        }
    }
    // Viewport mirrors: 選択 button (bottom-right, above local/global)
    // and モデル操作 combo (top-right). Positioned/synced by
    // LayoutViewportPanels / SyncViewportMirrorControls.
    if (!GetDlgItem(window, panel::kViewportSelectButton)) {
        HWND button = CreateWindowExW(
            0, L"BUTTON", english ? L"select" : L"選択",
            WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | BS_PUSHLIKE, 0, 0, 70, 26,
            window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(panel::kViewportSelectButton)),
            static_cast<HINSTANCE>(app->HInstance()), nullptr);
        if (button) {
            if (HWND ref = GetDlgItem(window, panel::kBoneSelectRadio))
                SendMessageW(button, WM_SETFONT, SendMessageW(ref, WM_GETFONT, 0, 0),
                             TRUE);
        }
    }
    if (!GetDlgItem(window, panel::kViewportModelCombo)) {
        HWND combo = CreateWindowExW(
            0, L"COMBOBOX", nullptr,
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL, 0, 0, 200, 300,
            window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(panel::kViewportModelCombo)),
            static_cast<HINSTANCE>(app->HInstance()), nullptr);
        if (combo) {
            if (HWND ref = GetDlgItem(window, panel::kMainComboModel))
                SendMessageW(combo, WM_SETFONT, SendMessageW(ref, WM_GETFONT, 0, 0),
                             TRUE);
        }
    }
    const struct {
        int id;
        const wchar_t* jp;
        const wchar_t* en;
        const wchar_t* tipJp;
        const wchar_t* tipEn;
        bool toggle = false; // push-like checkbox: checked paints teal
    } kKeyButtons[] = {
        {panel::kSelectAllKeysButton, L"全キー選択", L"All keys",
         L"全てのキーを選択（モデル: ボーン/モーフ/表示、カメラモード: 全グローバルトラック）",
         L"Select all keys (model: bone/morph/display; camera mode: all global tracks)"},
        {panel::kSelectTargetKeysButton, L"対象全キー", L"Sel tracks",
         L"選択中のボーン/モーフトラックの全キーを選択",
         L"Select all keys of the selected bone/morph tracks"},
        {panel::kPhysicsReleaseButton, L"物理解除", L"Phys off",
         L"選択中の物理ボーンを現在フレームで物理OFF＋位置/回転ゼロでキー登録（Ctrl+Z可）",
         L"Register physics OFF + zero pose at the current frame for selected physics bones"},
        {panel::kPasteToTargetButton, L"対象へペースト", L"Paste to sel.",
         L"コピーしたキーを選択中のボーン/モーフトラックへ貼り付け（現在フレーム基準）",
         L"Paste copied keys onto the selected bone/morph tracks at the current frame"},
        {panel::kExternalParentRecordButton, L"外部親1", L"Parent 1",
         L"外部親を設定したいボーンを記録する",
         L"Record the bone that should get an external parent"},
        {panel::kExternalParentApplyButton, L"外部親2", L"Parent 2",
         L"選択中のボーンを、記録したボーンの外部親にする",
         L"Make the selected bone the external parent of the recorded bone"},
        {panel::kDeleteRedundantKeysButton, L"不要キー削除", L"Redundant", nullptr, nullptr},
        {panel::kThinKeysButton, L"キー間引き", L"Thin keys", nullptr, nullptr},
        {panel::kCameraPipButton, L"カメラ小窓", L"Cam PiP",
         L"カメラ小窓の表示／非表示（表示メニューのカメラ小窓と同じ）",
         L"Toggle the camera PiP (same as View > Camera PiP)", true},
    };
    // One shared tooltip control for the custom row.
    static HWND tooltip = nullptr;
    if (!tooltip) {
        tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                                  WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, CW_USEDEFAULT,
                                  CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, window, nullptr,
                                  static_cast<HINSTANCE>(app->HInstance()), nullptr);
        if (tooltip)
            SendMessageW(tooltip, TTM_SETMAXTIPWIDTH, 0, 360);
    }
    for (const auto& spec : kKeyButtons) {
        HWND button = GetDlgItem(window, spec.id);
        if (!button) {
            button = CreateWindowExW(
                0, L"BUTTON", english ? spec.en : spec.jp,
                WS_CHILD | WS_VISIBLE |
                    (spec.toggle ? (BS_AUTOCHECKBOX | BS_PUSHLIKE) : BS_PUSHBUTTON),
                0, 0, 76, 18, window,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(spec.id)),
                static_cast<HINSTANCE>(app->HInstance()), nullptr);
            if (button) {
                if (HWND ref = GetDlgItem(window, panel::kCopyFramesButton))
                    SendMessageW(button, WM_SETFONT, SendMessageW(ref, WM_GETFONT, 0, 0), TRUE);
            }
        }
        if (button && tooltip && spec.tipJp) {
            TOOLINFOW tool{};
            tool.cbSize = sizeof(tool);
            tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
            tool.hwnd = window;
            tool.uId = reinterpret_cast<UINT_PTR>(button);
            tool.lpszText = const_cast<wchar_t*>(english ? spec.tipEn : spec.tipJp);
            SendMessageW(tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
        }
    }
    if (!GetDlgItem(window, panel::kCenterPlayButton)) {
        HWND button = CreateWindowExW(
            0, L"BUTTON", english ? L"Play" : L"再生",
            WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | BS_PUSHLIKE, 0, 0, 54, 24,
            window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(panel::kCenterPlayButton)),
            static_cast<HINSTANCE>(app->HInstance()), nullptr);
        if (button) {
            if (HWND ref = GetDlgItem(window, panel::kPlayButton))
                SendMessageW(button, WM_SETFONT, SendMessageW(ref, WM_GETFONT, 0, 0),
                             TRUE);
        }
    }
    EnumChildWindows(window, DarkenChild, 0);
    // The buttons above are created at 0,0, but SetupCustomMenus runs
    // after SetWindowPlacement already delivered the startup WM_SIZE,
    // so that layout ran before they existed. Lay out once now (same
    // bracket as WM_SIZE); otherwise they sit at the viewport's
    // top-left until the next resize or model load. Sync first so the
    // 表情確認 / カメラ小窓 toggle checks match their state.
    SyncCustomMenuChecks(app);
    app->WindowLayoutReady() = 0;
    HandleWindowSize(app);
    app->WindowLayoutReady() = 1;
    InvalidateRect(window, nullptr, TRUE);
    // Morph window is on by default (オプション > モーフ窓 to turn off);
    // open after layout so the right black bar geometry is known.
    if (MorphWindowEnabled(*app))
        OpenMorphWindow(app);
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

bool SafeFrameEnabled() {
    return g_safeEnabled;
}

int SafeFramePercent() {
    return g_safePercent;
}

int CrosshairSizePx() {
    return g_crosshairPx;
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
    int dialogX = 0, dialogY = 0;
    {
        // Centre on the main window, clamped to its monitor work area.
        dialogX = parentRect.left + ((parentRect.right - parentRect.left) - 256) / 2;
        dialogY = parentRect.top + ((parentRect.bottom - parentRect.top) - 168) / 2;
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoW(MonitorFromRect(&parentRect, MONITOR_DEFAULTTONEAREST), &mi)) {
            dialogX = std::clamp(dialogX, static_cast<int>(mi.rcWork.left),
                                 std::max(static_cast<int>(mi.rcWork.left),
                                          static_cast<int>(mi.rcWork.right) - 256));
            dialogY = std::clamp(dialogY, static_cast<int>(mi.rcWork.top),
                                 std::max(static_cast<int>(mi.rcWork.top),
                                          static_cast<int>(mi.rcWork.bottom) - 168));
        }
    }
    HWND dialog = CreateWindowExW(
        WS_EX_DLGMODALFRAME, L"MdsThinKeysDialog", L"キー間引き",
        WS_POPUP | WS_CAPTION | WS_SYSMENU, dialogX, dialogY, 256, 168,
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


namespace {
BOOL CALLBACK DarkenChild(HWND child, LPARAM);
} // namespace

// ---- open file location in Explorer (select the file) ----
void OpenFileLocation(const std::wstring& path) {
    if (path.empty())
        return;
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        // File gone: open its folder if that still exists.
        std::wstring folder = path;
        const std::size_t slash = folder.find_last_of(L"\\/");
        if (slash == std::wstring::npos)
            return;
        folder.resize(slash);
        ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    const std::wstring params = L"/select,\"" + path + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", params.c_str(), nullptr,
                  SW_SHOWNORMAL);
}

std::wstring EscapeMenuAmpersands(std::wstring label) {
    for (std::size_t pos = 0; (pos = label.find(L'&', pos)) != std::wstring::npos;
         pos += 2)
        label.insert(pos, 1, L'&');
    return label;
}

// Rebuild ファイル > モデルの保存場所を開く from the loaded models.
void RefreshModelLocationMenu(MMDApp* app) {
    if (!g_modelLocationMenu)
        return;
    while (GetMenuItemCount(g_modelLocationMenu) > 0)
        RemoveMenu(g_modelLocationMenu, 0, MF_BYPOSITION);
    int shown = 0;
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        auto* model = app->ModelSlot(slot);
        if (!model || !model->path[0])
            continue;
        std::wstring label = model->path;
        const std::size_t slash = label.find_last_of(L"\\/");
        if (slash != std::wstring::npos)
            label = label.substr(slash + 1);
        if (model->pmxTextBuffers[0] && model->pmxTextBuffers[0][0])
            label = std::wstring(model->pmxTextBuffers[0]) + L" (" + label + L")";
        AppendMenuW(g_modelLocationMenu, MF_STRING,
                    MDS_CMD_OPEN_MODEL_LOCATION_FIRST + static_cast<UINT>(slot),
                    EscapeMenuAmpersands(label).c_str());
        ++shown;
    }
    if (shown == 0)
        AppendMenuW(g_modelLocationMenu, MF_STRING | MF_GRAYED, 0,
                    app->EnglishUI() ? L"(no model)" : L"(モデルなし)");
}

// ---- 設定 dialog (オプション > 設定) ----
// First setting: Alembic default save folder. More option items move
// in here over time.
struct SettingsDialogState {
    MMDApp* app = nullptr;
    HWND folderEdit = nullptr;
    HWND boneThicknessEdit = nullptr;
    HWND boneMarkerEdit = nullptr;
    HWND viewFovEdit = nullptr;
    bool accepted = false;
};

LRESULT CALLBACK SettingsDialogProc(HWND hwnd, UINT message, WPARAM wParam,
                                    LPARAM lParam) {
    auto* state =
        reinterpret_cast<SettingsDialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_CREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        state = static_cast<SettingsDialogState*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        const HINSTANCE instance = create->hInstance;
        const bool english = state->app->EnglishUI() != 0;
        CreateWindowExW(0, L"STATIC", L"Alembic",
                        WS_CHILD | WS_VISIBLE, 17, 14, 290, 26, hwnd, nullptr, instance,
                        nullptr);
        CreateWindowExW(0, L"STATIC",
                        english ? L"Default save folder" : L"デフォルト保存先",
                        WS_CHILD | WS_VISIBLE, 17, 49, 290, 26, hwnd, nullptr, instance,
                        nullptr);
        state->folderEdit = CreateWindowExW(
            WS_EX_CLIENTEDGE, L"EDIT",
            files::AlembicDefaultFolder(*state->app).c_str(),
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP, 17, 81, 522, 35, hwnd,
            nullptr, instance, nullptr);
        CreateWindowExW(0, L"BUTTON", english ? L"Browse..." : L"参照...",
                        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, 551, 81, 116, 35, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(1001)),
                        instance, nullptr);
        CreateWindowExW(0, L"BUTTON", english ? L"Clear" : L"クリア",
                        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, 551, 125, 116, 35, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(1002)),
                        instance, nullptr);
        CreateWindowExW(0, L"STATIC",
                        english ? L"(empty: previous folder)"
                                : L"（空欄の場合は前回のフォルダ）",
                        WS_CHILD | WS_VISIBLE, 17, 125, 435, 26, hwnd, nullptr, instance,
                        nullptr);
        CreateWindowExW(0, L"STATIC",
                        english ? L"Settings folder (%APPDATA%)" : L"設定フォルダ（%APPDATA%）",
                        WS_CHILD | WS_VISIBLE, 17, 183, 435, 26, hwnd, nullptr, instance,
                        nullptr);
        CreateWindowExW(0, L"STATIC", SettingsFolder(state->app->ExeDir()).c_str(),
                        WS_CHILD | WS_VISIBLE | SS_PATHELLIPSIS, 17, 212, 522, 26, hwnd,
                        nullptr, instance, nullptr);
        CreateWindowExW(0, L"BUTTON", english ? L"Open" : L"開く",
                        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, 551, 206, 116, 35, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(1003)),
                        instance, nullptr);
        LoadBoneOverlaySettings();
        CreateWindowExW(0, L"STATIC",
                        english ? L"Bone overlay (world-size, %)" : L"ボーン表示（モデル基準サイズ、%）",
                        WS_CHILD | WS_VISIBLE, 17, 270, 522, 26, hwnd, nullptr, instance,
                        nullptr);
        CreateWindowExW(0, L"STATIC",
                        english ? L"Bone thickness" : L"ボーンの太さ",
                        WS_CHILD | WS_VISIBLE, 17, 307, 232, 26, hwnd, nullptr, instance,
                        nullptr);
        wchar_t percent[32] = {};
        swprintf_s(percent, L"%d", static_cast<int>(BoneThicknessMultiplier() * 100.0f + 0.5f));
        state->boneThicknessEdit = CreateWindowExW(
            WS_EX_CLIENTEDGE, L"EDIT", percent,
            WS_CHILD | WS_VISIBLE | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP, 261, 302, 102, 35, hwnd, nullptr, instance, nullptr);
        CreateWindowExW(0, L"STATIC",
                        english ? L"Marker size (circle/square)" : L"マーカーの大きさ（円・四角）",
                        WS_CHILD | WS_VISIBLE, 17, 354, 232, 26, hwnd, nullptr, instance,
                        nullptr);
        swprintf_s(percent, L"%d", static_cast<int>(BoneMarkerMultiplier() * 100.0f + 0.5f));
        state->boneMarkerEdit = CreateWindowExW(
            WS_EX_CLIENTEDGE, L"EDIT", percent,
            WS_CHILD | WS_VISIBLE | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP, 261, 348, 102, 35, hwnd, nullptr, instance, nullptr);
        CreateWindowExW(0, L"STATIC",
                        english ? L"(25-300, 100 = default)" : L"（25〜300、100が標準）",
                        WS_CHILD | WS_VISIBLE, 380, 354, 290, 26, hwnd, nullptr, instance,
                        nullptr);
        LoadViewPresetFov();
        CreateWindowExW(0, L"STATIC",
                        english ? L"Viewpoint preset FOV (degrees)"
                                : L"視点切替時の視野角（度）",
                        WS_CHILD | WS_VISIBLE, 17, 400, 290, 26, hwnd, nullptr,
                        instance, nullptr);
        swprintf_s(percent, L"%d", static_cast<int>(ViewPresetFov() + 0.5f));
        state->viewFovEdit = CreateWindowExW(
            WS_EX_CLIENTEDGE, L"EDIT", percent,
            WS_CHILD | WS_VISIBLE | ES_NUMBER | ES_AUTOHSCROLL | WS_TABSTOP, 319, 394, 102, 35, hwnd, nullptr, instance, nullptr);
        CreateWindowExW(0, L"STATIC",
                        english ? L"(1-125, default 30)" : L"（1〜125、標準30）",
                        WS_CHILD | WS_VISIBLE, 435, 400, 232, 26, hwnd, nullptr,
                        instance, nullptr);
        CreateWindowExW(0, L"BUTTON", L"OK",
                        WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON | WS_TABSTOP, 423, 458, 116, 38, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDOK)),
                        instance, nullptr);
        CreateWindowExW(0, L"BUTTON", english ? L"Cancel" : L"キャンセル",
                        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, 551, 458, 116, 38, hwnd,
                        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDCANCEL)), instance,
                        nullptr);
        EnumChildWindows(hwnd, DarkenChild, 0);
        {
            static HFONT settingsFont = CreateFontW(
                -17, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                DEFAULT_PITCH | FF_DONTCARE, L"Yu Gothic UI");
            if (settingsFont) {
                EnumChildWindows(
                    hwnd,
                    [](HWND child, LPARAM font) -> BOOL {
                        SendMessageW(child, WM_SETFONT,
                                     static_cast<WPARAM>(font), TRUE);
                        return TRUE;
                    },
                    reinterpret_cast<LPARAM>(settingsFont));
            }
        }
        return 0;
    }
    if (message == WM_CTLCOLORSTATIC || message == WM_CTLCOLOREDIT) {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, RGB(0xE8, 0xE8, 0xEA));
        SetBkColor(dc, message == WM_CTLCOLOREDIT ? RGB(0x1E, 0x1E, 0x20)
                                                  : RGB(0x2B, 0x2B, 0x2E));
        static HBRUSH editBrush = CreateSolidBrush(RGB(0x1E, 0x1E, 0x20));
        static HBRUSH bgBrush = CreateSolidBrush(RGB(0x2B, 0x2B, 0x2E));
        return reinterpret_cast<LRESULT>(message == WM_CTLCOLOREDIT ? editBrush
                                                                     : bgBrush);
    }
    if (message == WM_COMMAND && state) {
        const int id = LOWORD(wParam);
        if (id == 1001) { // browse folder (modern Explorer-style picker)
            IFileOpenDialog* dialog = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr,
                                           CLSCTX_INPROC_SERVER,
                                           IID_PPV_ARGS(&dialog)))) {
                DWORD options = 0;
                dialog->GetOptions(&options);
                dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM |
                                   FOS_PATHMUSTEXIST);
                dialog->SetTitle(state->app->EnglishUI()
                                     ? L"Alembic default save folder"
                                     : L"Alembicのデフォルト保存先");
                wchar_t current[1024] = {};
                GetWindowTextW(state->folderEdit, current,
                               static_cast<int>(_countof(current)));
                if (current[0]) {
                    IShellItem* folderItem = nullptr;
                    if (SUCCEEDED(SHCreateItemFromParsingName(
                            current, nullptr, IID_PPV_ARGS(&folderItem)))) {
                        dialog->SetFolder(folderItem);
                        folderItem->Release();
                    }
                }
                if (SUCCEEDED(dialog->Show(hwnd))) {
                    IShellItem* result = nullptr;
                    if (SUCCEEDED(dialog->GetResult(&result))) {
                        PWSTR path = nullptr;
                        if (SUCCEEDED(result->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                            SetWindowTextW(state->folderEdit, path);
                            CoTaskMemFree(path);
                        }
                        result->Release();
                    }
                }
                dialog->Release();
            }
            return 0;
        }
        if (id == 1003) {
            ShellExecuteW(hwnd, L"open", SettingsFolder(state->app->ExeDir()).c_str(),
                          nullptr, nullptr, SW_SHOWNORMAL);
            return 0;
        }
        if (id == 1002) {
            SetWindowTextW(state->folderEdit, L"");
            return 0;
        }
        if (id == IDOK) {
            wchar_t text[1024] = {};
            GetWindowTextW(state->folderEdit, text, static_cast<int>(_countof(text)));
            files::SetAlembicDefaultFolder(*state->app, text);
            const auto percentValue = [](HWND edit, float fallback) {
                wchar_t buffer[32] = {};
                GetWindowTextW(edit, buffer, static_cast<int>(_countof(buffer)));
                const int value = _wtoi(buffer);
                return value > 0 ? std::clamp(value / 100.0f, 0.25f, 3.0f) : fallback;
            };
            BoneThicknessMultiplier() =
                percentValue(state->boneThicknessEdit, BoneThicknessMultiplier());
            BoneMarkerMultiplier() =
                percentValue(state->boneMarkerEdit, BoneMarkerMultiplier());
            SaveBoneOverlaySettings();
            {
                wchar_t buffer[32] = {};
                GetWindowTextW(state->viewFovEdit, buffer,
                               static_cast<int>(_countof(buffer)));
                const int value = _wtoi(buffer);
                if (value > 0) {
                    ViewPresetFov() =
                        static_cast<float>(std::clamp(value, 1, 125));
                    SaveViewPresetFov();
                }
            }
            state->accepted = true;
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == IDCANCEL) {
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

void ShowSettingsDialog(MMDApp* app) {
    static bool registered = false;
    const HINSTANCE instance = static_cast<HINSTANCE>(app->HInstance());
    if (!registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = SettingsDialogProc;
        wc.hInstance = instance;
        wc.lpszClassName = L"MdsSettingsDialog";
        wc.hbrBackground = CreateSolidBrush(RGB(0x2B, 0x2B, 0x2E));
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(IDC_ARROW));
        if (!RegisterClassW(&wc))
            return;
        registered = true;
    }
    SettingsDialogState state;
    state.app = app;
    HWND parent = app->MainWindow();
    RECT parentRect{};
    GetWindowRect(parent, &parentRect);
    int dialogX = 0, dialogY = 0;
    {
        // Centre on the main window, clamped to its monitor work area.
        dialogX = parentRect.left + ((parentRect.right - parentRect.left) - 714) / 2;
        dialogY = parentRect.top + ((parentRect.bottom - parentRect.top) - 560) / 2;
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoW(MonitorFromRect(&parentRect, MONITOR_DEFAULTTONEAREST), &mi)) {
            dialogX = std::clamp(dialogX, static_cast<int>(mi.rcWork.left),
                                 std::max(static_cast<int>(mi.rcWork.left),
                                          static_cast<int>(mi.rcWork.right) - 714));
            dialogY = std::clamp(dialogY, static_cast<int>(mi.rcWork.top),
                                 std::max(static_cast<int>(mi.rcWork.top),
                                          static_cast<int>(mi.rcWork.bottom) - 560));
        }
    }
    HWND dialog = CreateWindowExW(
        WS_EX_DLGMODALFRAME, L"MdsSettingsDialog",
        app->EnglishUI() ? L"Settings" : L"設定",
        WS_POPUP | WS_CAPTION | WS_SYSMENU, dialogX, dialogY, 714, 560, parent,
        nullptr, instance, &state);
    if (!dialog)
        return;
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
}

bool HandleCustomMenuCommand(MMDApp* app, int id) {
    if (id == panel::kCenterPlayButton) {
        // Mirror the existing play button (auto-check already flipped
        // this one) and run its command.
        const bool checked =
            IsDlgButtonChecked(app->MainWindow(), panel::kCenterPlayButton) ==
            BST_CHECKED;
        CheckDlgButton(app->MainWindow(), panel::kPlayButton,
                       checked ? BST_CHECKED : BST_UNCHECKED);
        SendMessageW(app->MainWindow(), WM_COMMAND, panel::kPlayButton, 0);
        return true;
    }
    if (id == panel::kPlayButton) {
        // Keep the centre play button in sync; fall through to the
        // normal playback toggle.
        CheckDlgButton(app->MainWindow(), panel::kCenterPlayButton,
                       IsDlgButtonChecked(app->MainWindow(), panel::kPlayButton));
        return false;
    }
    if (id == panel::kViewportSelectButton) {
        // Mirror of ボーン操作 > 選択: check the original radio and run
        // its command; sync refreshes this button's checked state.
        CheckDlgButton(app->MainWindow(), panel::kBoneSelectRadio, BST_CHECKED);
        SendMessageW(app->MainWindow(), WM_COMMAND, panel::kBoneSelectRadio, 0);
        SyncViewportMirrorControls(app);
        return true;
    }
    if (id == MDS_CMD_LOAD_MOTION_RETARGET) {
        wchar_t path[MAX_PATH] = {};
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = app->MainWindow();
        dialog.lpstrFilter = L"Vocaloid Motion Data files(*.vmd)\0*.vmd\0All files(*.*)\0*.*\0";
        dialog.lpstrFile = path;
        dialog.nMaxFile = MAX_PATH;
        dialog.lpstrTitle = app->EnglishUI() ? L"Load motion (retarget)"
                                             : L"モーション読込（リターゲット）";
        dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;
        if (GetOpenFileNameW(&dialog)) {
            LoadVmdMotionRetarget(*app, path);
            files::AddRecentMotion(*app, path);
            app->SceneModified() = 1;
            app->PhysicsResetPending() = 1;
        }
        return true;
    }
    if (id == MDS_CMD_SETTINGS) {
        ShowSettingsDialog(app);
        return true;
    }
    if (id == MDS_CMD_OPEN_PROJECT_LOCATION) {
        if (*app->EnvFileName())
            OpenFileLocation(app->EnvFileName());
        return true;
    }
    if (id >= MDS_CMD_OPEN_MODEL_LOCATION_FIRST &&
        id <= MDS_CMD_OPEN_MODEL_LOCATION_LAST) {
        const int slot = id - MDS_CMD_OPEN_MODEL_LOCATION_FIRST;
        if (slot < kModelSlotCount) {
            if (auto* model = app->ModelSlot(slot); model && model->path[0])
                OpenFileLocation(model->path);
        }
        return true;
    }
    if (id == MDS_CMD_SHORTCUT_SETTINGS) {
        ShowShortcutSettingsDialog(app);
        return true;
    }
    if (HandleKeyActionButton(app, id))
        return true;
    if (id == MDS_CMD_MORPH_WINDOW) {
        OpenMorphWindow(app);
        return true;
    }
    if (id == MDS_CMD_MORPH_WINDOW_TOGGLE) {
        SetMorphWindowEnabled(app, !MorphWindowEnabled(*app));
        SyncCustomMenuChecks(app);
        InvalidateRect(app->MainWindow(), nullptr, FALSE);
        return true;
    }
    if (id == MDS_CMD_INCREMENT_AND_SAVE) {
        files::IncrementAndSave(*app);
        return true;
    }
    if (id == MDS_CMD_RESET_POSITION_ROTATION) {
        if (app->CameraMode())
            SendMessageA(app->MainWindow(), WM_COMMAND, panel::kResetCameraButton, 0);
        else if (app->SelectedModel())
            ResetSelectedBonePose(app);
        InvalidateRect(app->MainWindow(), nullptr, FALSE);
        return true;
    }
    if (id == MDS_CMD_SAFE_FRAME_TOGGLE) {
        LoadSafeSettings(*app);
        g_safeEnabled = !g_safeEnabled;
        SaveSafeSettings(*app);
        SyncCustomMenuChecks(app);
        InvalidateRect(app->MainWindow(), nullptr, FALSE);
        return true;
    }
    if (id >= MDS_CMD_SAFE_FRAME_SIZE_FIRST && id <= MDS_CMD_SAFE_FRAME_SIZE_LAST) {
        LoadSafeSettings(*app);
        g_safePercent = kSafePercents[id - MDS_CMD_SAFE_FRAME_SIZE_FIRST];
        SaveSafeSettings(*app);
        SyncCustomMenuChecks(app);
        InvalidateRect(app->MainWindow(), nullptr, FALSE);
        return true;
    }
    if (id >= MDS_CMD_CROSSHAIR_SIZE_FIRST && id <= MDS_CMD_CROSSHAIR_SIZE_LAST) {
        LoadSafeSettings(*app);
        g_crosshairPx = kCrosshairSizes[id - MDS_CMD_CROSSHAIR_SIZE_FIRST];
        SaveSafeSettings(*app);
        SyncCustomMenuChecks(app);
        InvalidateRect(app->MainWindow(), nullptr, FALSE);
        return true;
    }
    if (id == panel::kFaceCheckButton || id == MDS_CMD_FACE_CHECK_TOGGLE) {
        ToggleFaceCheck(*app);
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
            // Selected keys only; -1 = nothing eligible is selected.
            marked = mdl::MarkThinnedModelKeys(*model, state.interval, state.bones,
                                               state.morphs);
            if (marked < 0) {
                MessageBoxW(app->MainWindow(),
                            app->EnglishUI()
                                ? L"No keys are selected. Select the keys to thin first."
                                : L"キーが選択されていません。間引きたいキーを先に選択してください。",
                            title, MB_OK | MB_TOPMOST);
                return true;
            }
        }
        if (marked > 0) {
            DeleteMarkedKeyframes(app);
            app->SceneModified() = 1;
        }
        ReportDeletedKeys(*app, marked, title);
        InvalidateRect(app->MainWindow(), nullptr, FALSE);
        return true;
    }
    if (id == MDS_CMD_MORPH_DOCK_RIGHT_BAR || id == MDS_CMD_MORPH_FLOATING) {
        SetMorphWindowDocked(app, id == MDS_CMD_MORPH_DOCK_RIGHT_BAR);
        SyncCustomMenuChecks(app);
        return true;
    }
    if ((id >= MDS_CMD_PIP_POS_BOTTOM_RIGHT && id <= MDS_CMD_PIP_POS_LEFT_BAR) ||
        (id >= MDS_CMD_PIP_POS_LEFT_BAR_TOP && id <= MDS_CMD_PIP_POS_RIGHT_BAR_MID)) {
        LoadPipSettings(*app);
        g_pipPosition = id <= MDS_CMD_PIP_POS_LEFT_BAR
                            ? id - MDS_CMD_PIP_POS_BOTTOM_RIGHT
                            : 6 + (id - MDS_CMD_PIP_POS_LEFT_BAR_TOP);
        SavePipSettings(*app);
        SyncCustomMenuChecks(app);
        InvalidateRect(app->MainWindow(), nullptr, FALSE);
        return true;
    }
    if (id == MDS_CMD_PIP_SIZE_BAR_WIDTH ||
        (id >= MDS_CMD_PIP_SIZE_SMALL && id <= MDS_CMD_PIP_SIZE_LARGE)) {
        LoadPipSettings(*app);
        static constexpr int kPercents[] = {20, 25, 40};
        g_pipSizePercent =
            id == MDS_CMD_PIP_SIZE_BAR_WIDTH ? 0 : kPercents[id - MDS_CMD_PIP_SIZE_SMALL];
        SavePipSettings(*app);
        SyncCustomMenuChecks(app);
        InvalidateRect(app->MainWindow(), nullptr, FALSE);
        return true;
    }
    if (id == MDS_CMD_TOGGLE_CAMERA_PIP || id == panel::kCameraPipButton) {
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
