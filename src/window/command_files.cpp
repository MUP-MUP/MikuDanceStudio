#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "file_dialog.hpp"
#include "settings_path.hpp"

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

#include "mikudancestudio/menu_commands.h"

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/motion_files.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio::files {
namespace {
template <class Key> bool HasSelectedFrame(const Key* keys, std::size_t count) {
    return keys &&
           std::any_of(keys, keys + count, [](const Key& key) { return key.allocated != 0; });
}

template <class Key> bool HasSelectedGlobalFrame(const Key* keys) {
    return keys && std::any_of(keys, keys + mdl::kTimelineKeyCapacity,
                               [](const Key& key) { return key.selected != 0; });
}

bool CanSaveMotion(MMDApp& app) {
    if (app.CameraMode())
        return HasSelectedGlobalFrame(app.CameraKeys()) ||
               HasSelectedGlobalFrame(app.LightKeys()) || HasSelectedGlobalFrame(app.ShadowKeys());

    const auto* model = app.SelectedModel();
    return model && (HasSelectedFrame(model->boneKeys, mdl::kBoneKeyCapacity) ||
                     HasSelectedFrame(model->morphKeys, mdl::kMorphKeyCapacity) ||
                     HasSelectedFrame(model->displayKeys, mdl::kDisplayKeyCapacity));
}
} // namespace

bool ConfirmClose(MMDApp& app) {
    const bool enhanced = app.EnhancedModelDirty() != 0;
    if (!enhanced && !app.SceneModified())
        return true;

    constexpr UINT flags = MB_OKCANCEL | MB_TOPMOST;
    if (app.EnglishUI()) {
        const char* message =
            enhanced ? "There is a enhanced model not preserved by 'save enhanced model'.\n\n"
                       "Do you realy quit?"
                     : "There is a change point not preserved.\n\nDo you realy quit?";
        return MessageBoxA(app.MainWindow(), message, "quit", flags) == IDOK;
    }
    const wchar_t* message =
        enhanced
            ? L"'拡張モデル保存'していない拡張編集したモデルがあります\n\n終了してよろしいですか？"
            : L"保存していない変更点があります\n\n終了してよろしいですか？";
    return JapaneseMessage(app, message, L"終了", flags) == IDOK;
}

bool ConfirmOpenProject(MMDApp& app, bool topmost) {
    if (!app.SceneModified())
        return true;
    const UINT flags = MB_OKCANCEL | (topmost ? MB_TOPMOST : 0);
    if (app.EnglishUI())
        return MessageBoxA(app.MainWindow(),
                           "There is a change point not preserved.\n\nAre you OK?",
                           "open file data", flags) == IDOK;
    return JapaneseMessage(app,
                           L"保存していない変更点があります\n\nこのままロードしてよろしいですか？",
                           L"ファイルを開く", flags) == IDOK;
}

void NewProject(MMDApp& app) {
    app.state.enterKeyState = 1;
    const UINT flags = MB_OKCANCEL | MB_TOPMOST;
    const int result =
        app.EnglishUI()
            ? MessageBoxA(app.MainWindow(), "The existing state will be annulled.\n\nAre you OK?",
                          "new", flags)
            : JapaneseMessage(app, L"現在の状態は破棄されます\n\nよろしいですか？", L"新規作成",
                              flags);
    if (result == IDOK)
        ResetAppState(&app);
}

void OpenProject(MMDApp& app) {
    app.state.enterKeyState = 1;
    if (ConfirmOpenProject(app, true))
        Open(app, Type::Project);
}

void SaveProject(MMDApp& app) {
    app.LetterKeyState(LetterKey::S) = 1;
    if (*app.EnvFileName()) {
        SaveSceneFile(app);
        AddRecentProject(app, app.EnvFileName());
    } else
        SaveProjectAs(app);
}

void SaveProjectAs(MMDApp& app) {
    app.LetterKeyState(LetterKey::A) = 1;
    app.state.enterKeyState = 1;
    Path path;
    if (ChooseOutput(app, Output::Project, path)) {
        wcscpy_s(app.state.envFileName, path);
        SaveSceneFile(app);
        AddRecentProject(app, path);
    }
}

// Increment and Save (After Effects style): bump the last number
// group in the current project file name (zero padding preserved;
// no number -> append _2) and save under the new name. Unsaved
// projects fall back to Save As.
void IncrementAndSave(MMDApp& app) {
    app.state.enterKeyState = 1;
    if (!*app.EnvFileName()) {
        SaveProjectAs(app);
        return;
    }
    std::wstring path = app.EnvFileName();
    const std::size_t slash = path.find_last_of(L"\\/");
    const std::size_t nameStart = slash == std::wstring::npos ? 0 : slash + 1;
    const std::size_t dot = path.find_last_of(L'.');
    const std::size_t stemEnd =
        (dot != std::wstring::npos && dot > nameStart) ? dot : path.size();
    std::size_t numEnd = stemEnd;
    while (numEnd > nameStart && path[numEnd - 1] < L'0' || numEnd > nameStart && path[numEnd - 1] > L'9')
        --numEnd;
    std::size_t numStart = numEnd;
    while (numStart > nameStart && path[numStart - 1] >= L'0' && path[numStart - 1] <= L'9')
        --numStart;
    std::wstring next;
    if (numStart == numEnd) {
        next = path.substr(0, stemEnd) + L"_2" + path.substr(stemEnd);
    } else {
        const long long value = std::wcstoll(path.substr(numStart, numEnd - numStart).c_str(),
                                             nullptr, 10) + 1;
        std::wstring digits = std::to_wstring(value);
        if (digits.size() < numEnd - numStart)
            digits.insert(0, numEnd - numStart - digits.size(), L'0');
        next = path.substr(0, numStart) + digits + path.substr(numEnd);
    }
    if (next.size() >= 256) {
        SaveProjectAs(app);
        return;
    }
    wcscpy_s(app.state.envFileName, next.c_str());
    SaveSceneFile(app);
    AddRecentProject(app, next.c_str());
}

void SavePose(MMDApp& app) {
    if (app.CameraMode())
        return;
    const auto* model = app.SelectedModel();
    const bool selected = model && model->boneSelection &&
                          std::any_of(model->boneSelection, model->boneSelection + model->boneCount,
                                      [](unsigned char value) { return value != 0; });
    app.state.enterKeyState = 1;
    if (!selected) {
        if (app.EnglishUI())
            MessageBoxA(app.MainWindow(),
                        "Pose data will be saved only selected bone.\nPlease select bone.",
                        "save pose data", MB_TOPMOST);
        else
            JapaneseMessage(app,
                            L"ポーズデータは選択されたボーンのみがセーブされます\n"
                            L"ボーンの一部、もしくは全てを選択してください",
                            L"ポーズデータ保存", MB_TOPMOST);
        return;
    }
    Path path;
    if (ChooseOutput(app, Output::Pose, path))
        SaveVpdFile(app, path);
}

void SaveMotion(MMDApp& app) {
    app.LetterKeyState(LetterKey::L) = 1;
    app.state.enterKeyState = 1;
    if (!CanSaveMotion(app)) {
        if (app.EnglishUI())
            MessageBoxA(
                app.MainWindow(),
                "Motion data will be saved only selected frame point.\nPlease select frame point.",
                "save motion data", MB_TOPMOST);
        else
            JapaneseMessage(app,
                            L"モーションデータは選択されたフレームポイントがセーブされます\n"
                            L"フレームの一部、もしくは全てを選択してください",
                            L"モーションデータ保存", MB_TOPMOST);
        return;
    }
    Path path;
    if (ChooseOutput(app, Output::Motion, path))
        SaveVmdFile(app, path);
}

// --- recent PMM projects (Data\recent_pmm.txt, UTF-8, newest first) -------
namespace {
constexpr std::size_t kRecentLimit = 10;
std::vector<std::wstring> g_recentProjects;
bool g_recentLoaded = false;
HMENU g_recentMenu = nullptr;

std::wstring RecentFilePath(MMDApp& app) {
    return SettingsFilePath(app.ExeDir(), L"recent_pmm.txt");
}

void LoadRecentProjects(MMDApp& app) {
    if (g_recentLoaded)
        return;
    g_recentLoaded = true;
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, RecentFilePath(app).c_str(), L"rb") != 0 || !stream)
        return;
    char line[1024];
    while (std::fgets(line, sizeof(line), stream) && g_recentProjects.size() < kRecentLimit) {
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
        g_recentProjects.push_back(wide);
    }
    std::fclose(stream);
}

void SaveRecentProjects(MMDApp& app) {
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, RecentFilePath(app).c_str(), L"wb") != 0 || !stream)
        return;
    for (const auto& path : g_recentProjects) {
        const int size = WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, nullptr, 0, nullptr,
                                             nullptr);
        if (size <= 1)
            continue;
        std::string utf8(static_cast<std::size_t>(size - 1), '\0');
        WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, utf8.data(), size, nullptr, nullptr);
        std::fwrite(utf8.data(), 1, utf8.size(), stream);
        std::fputc('\n', stream);
    }
    std::fclose(stream);
}
} // namespace

void RefreshRecentMenu(MMDApp& app) {
    LoadRecentProjects(app);
    HMENU menu = GetMenu(app.MainWindow());
    if (!menu)
        return;
    HMENU fileMenu = GetSubMenu(menu, 0);
    if (!fileMenu)
        return;
    if (g_recentMenu) {
        for (int i = GetMenuItemCount(fileMenu) - 1; i >= 0; --i) {
            if (GetSubMenu(fileMenu, i) == g_recentMenu)
                RemoveMenu(fileMenu, static_cast<UINT>(i), MF_BYPOSITION);
        }
        DestroyMenu(g_recentMenu);
        g_recentMenu = nullptr;
    }
    g_recentMenu = CreatePopupMenu();
    if (g_recentProjects.empty()) {
        AppendMenuW(g_recentMenu, MF_STRING | MF_GRAYED, 0,
                    app.EnglishUI() ? L"(none)" : L"(\u306a\u3057)");
    } else {
        for (std::size_t i = 0; i < g_recentProjects.size() && i < kRecentLimit; ++i) {
            const std::wstring& path = g_recentProjects[i];
            // Label: file name plus up to two parent directory levels,
            // e.g. grandparent\parent\file.pmm.
            std::wstring label = path;
            {
                std::size_t cut = std::wstring::npos;
                std::size_t searchEnd = path.size();
                for (int level = 0; level < 3; ++level) {
                    const std::size_t slash = path.find_last_of(L"\\/", searchEnd - 1);
                    if (slash == std::wstring::npos || slash == 0) {
                        cut = std::wstring::npos;
                        break;
                    }
                    cut = slash + 1;
                    searchEnd = slash;
                }
                if (cut != std::wstring::npos)
                    label = path.substr(cut);
            }
            // Escape & so filenames are not treated as mnemonics.
            for (std::size_t pos = 0; (pos = label.find(L'&', pos)) != std::wstring::npos;
                 pos += 2)
                label.insert(pos, 1, L'&');
            const bool exists = GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
            AppendMenuW(g_recentMenu, MF_STRING | (exists ? 0 : MF_GRAYED),
                        MDS_CMD_RECENT_PROJECT_FIRST + static_cast<UINT>(i), label.c_str());
        }
    }
    // Insert right after 開く (205); the reorganised menu keeps it there.
    int insertPos = GetMenuItemCount(fileMenu);
    for (int i = 0; i < GetMenuItemCount(fileMenu); ++i) {
        if (GetMenuItemID(fileMenu, i) == 205) {
            insertPos = i + 1;
            break;
        }
    }
    InsertMenuW(fileMenu, static_cast<UINT>(insertPos), MF_BYPOSITION | MF_POPUP,
                reinterpret_cast<UINT_PTR>(g_recentMenu),
                app.EnglishUI() ? L"Recent projects" : L"\u6700\u8fd1\u4f7f\u3063\u305f\u30d7\u30ed\u30b8\u30a7\u30af\u30c8");
    DarkenMenus(&app); // convert the rebuilt submenu to dark owner-draw
}

void AddRecentProject(MMDApp& app, const wchar_t* path) {
    if (!path || !*path)
        return;
    LoadRecentProjects(app);
    const std::wstring entry(path);
    g_recentProjects.erase(
        std::remove_if(g_recentProjects.begin(), g_recentProjects.end(),
                       [&](const std::wstring& item) { return _wcsicmp(item.c_str(), path) == 0; }),
        g_recentProjects.end());
    g_recentProjects.insert(g_recentProjects.begin(), entry);
    if (g_recentProjects.size() > kRecentLimit)
        g_recentProjects.resize(kRecentLimit);
    SaveRecentProjects(app);
    RefreshRecentMenu(app);
}

void OpenRecentProject(MMDApp& app, int index) {
    LoadRecentProjects(app);
    if (index < 0 || static_cast<std::size_t>(index) >= g_recentProjects.size())
        return;
    const std::wstring path = g_recentProjects[static_cast<std::size_t>(index)];
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        g_recentProjects.erase(g_recentProjects.begin() + index);
        SaveRecentProjects(app);
        RefreshRecentMenu(app);
        if (app.EnglishUI())
            MessageBoxA(app.MainWindow(), "The file no longer exists.", "recent projects",
                        MB_OK | MB_TOPMOST);
        else
            JapaneseMessage(app, L"\u30d5\u30a1\u30a4\u30eb\u304c\u898b\u3064\u304b\u308a\u307e\u305b\u3093\u3002",
                            L"\u6700\u8fd1\u4f7f\u3063\u305f\u30d7\u30ed\u30b8\u30a7\u30af\u30c8", MB_OK | MB_TOPMOST);
        return;
    }
    if (ConfirmOpenProject(app, true))
        OpenProjectPath(app, path.c_str());
}
// --- recent models (Data\recent_models.txt, UTF-8, newest first) ---------
namespace {
std::vector<std::wstring> g_recentModels;
bool g_recentModelsLoaded = false;
HMENU g_recentModelsMenu = nullptr;

std::wstring RecentModelsFilePath(MMDApp& app) {
    return SettingsFilePath(app.ExeDir(), L"recent_models.txt");
}

void LoadRecentModels(MMDApp& app) {
    if (g_recentModelsLoaded)
        return;
    g_recentModelsLoaded = true;
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, RecentModelsFilePath(app).c_str(), L"rb") != 0 || !stream)
        return;
    char line[1024];
    while (std::fgets(line, sizeof(line), stream) && g_recentModels.size() < kRecentLimit) {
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
        g_recentModels.push_back(wide);
    }
    std::fclose(stream);
}

void SaveRecentModels(MMDApp& app) {
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, RecentModelsFilePath(app).c_str(), L"wb") != 0 || !stream)
        return;
    for (const auto& path : g_recentModels) {
        const int size = WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, nullptr, 0, nullptr,
                                             nullptr);
        if (size <= 1)
            continue;
        std::string utf8(static_cast<std::size_t>(size - 1), '\0');
        WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, utf8.data(), size, nullptr, nullptr);
        std::fwrite(utf8.data(), 1, utf8.size(), stream);
        std::fputc('\n', stream);
    }
    std::fclose(stream);
}

std::wstring RecentLabel(const std::wstring& path) {
    const std::size_t slash = path.find_last_of(L"\\/");
    std::wstring label = slash == std::wstring::npos ? path : path.substr(slash + 1);
    for (std::size_t pos = 0; (pos = label.find(L'&', pos)) != std::wstring::npos; pos += 2)
        label.insert(pos, 1, L'&');
    return label;
}
} // namespace

void RefreshRecentModelsMenu(MMDApp& app) {
    LoadRecentModels(app);
    HMENU menu = GetMenu(app.MainWindow());
    if (!menu)
        return;
    HMENU fileMenu = GetSubMenu(menu, 0);
    if (!fileMenu)
        return;
    if (g_recentModelsMenu) {
        for (int i = GetMenuItemCount(fileMenu) - 1; i >= 0; --i) {
            if (GetSubMenu(fileMenu, i) == g_recentModelsMenu)
                RemoveMenu(fileMenu, static_cast<UINT>(i), MF_BYPOSITION);
        }
        DestroyMenu(g_recentModelsMenu);
        g_recentModelsMenu = nullptr;
    }
    g_recentModelsMenu = CreatePopupMenu();
    if (g_recentModels.empty()) {
        AppendMenuW(g_recentModelsMenu, MF_STRING | MF_GRAYED, 0,
                    app.EnglishUI() ? L"(none)" : L"(\u306a\u3057)");
    } else {
        for (std::size_t i = 0; i < g_recentModels.size() && i < kRecentLimit; ++i) {
            const bool exists =
                GetFileAttributesW(g_recentModels[i].c_str()) != INVALID_FILE_ATTRIBUTES;
            AppendMenuW(g_recentModelsMenu, MF_STRING | (exists ? 0 : MF_GRAYED),
                        MDS_CMD_RECENT_MODEL_FIRST + static_cast<UINT>(i),
                        RecentLabel(g_recentModels[i]).c_str());
        }
    }
    // Insert after 最近使ったプロジェクト, else after 開く (205).
    int insertPos = GetMenuItemCount(fileMenu);
    for (int i = 0; i < GetMenuItemCount(fileMenu); ++i) {
        if (g_recentMenu && GetSubMenu(fileMenu, i) == g_recentMenu) {
            insertPos = i + 1;
            break;
        }
        if (GetMenuItemID(fileMenu, i) == 205)
            insertPos = i + 1;
    }
    InsertMenuW(fileMenu, static_cast<UINT>(insertPos), MF_BYPOSITION | MF_POPUP,
                reinterpret_cast<UINT_PTR>(g_recentModelsMenu),
                app.EnglishUI() ? L"Recent models"
                                : L"\u6700\u8fd1\u8aad\u307f\u8fbc\u3093\u3060\u30e2\u30c7\u30eb");
    DarkenMenus(&app); // convert the rebuilt submenu to dark owner-draw
}

void AddRecentModel(MMDApp& app, const wchar_t* path) {
    if (!path || !*path)
        return;
    LoadRecentModels(app);
    g_recentModels.erase(
        std::remove_if(g_recentModels.begin(), g_recentModels.end(),
                       [&](const std::wstring& item) { return _wcsicmp(item.c_str(), path) == 0; }),
        g_recentModels.end());
    g_recentModels.insert(g_recentModels.begin(), std::wstring(path));
    if (g_recentModels.size() > kRecentLimit)
        g_recentModels.resize(kRecentLimit);
    SaveRecentModels(app);
    RefreshRecentModelsMenu(app);
}

void OpenRecentModel(MMDApp& app, int index) {
    LoadRecentModels(app);
    if (index < 0 || static_cast<std::size_t>(index) >= g_recentModels.size())
        return;
    const std::wstring path = g_recentModels[static_cast<std::size_t>(index)];
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        g_recentModels.erase(g_recentModels.begin() + index);
        SaveRecentModels(app);
        RefreshRecentModelsMenu(app);
        if (app.EnglishUI())
            MessageBoxA(app.MainWindow(), "The file no longer exists.", "recent models",
                        MB_OK | MB_TOPMOST);
        else
            JapaneseMessage(app, L"\u30d5\u30a1\u30a4\u30eb\u304c\u898b\u3064\u304b\u308a\u307e\u305b\u3093\u3002",
                            L"\u6700\u8fd1\u8aad\u307f\u8fbc\u3093\u3060\u30e2\u30c7\u30eb",
                            MB_OK | MB_TOPMOST);
        return;
    }
    LoadModelFile(&app, path.c_str());
    AddRecentModel(app, path.c_str());
}

// --- recent motions (AppData recent_motions.txt, UTF-8, newest first) ---
namespace {
std::vector<std::wstring> g_recentMotions;
bool g_recentMotionsLoaded = false;
HMENU g_recentMotionsMenu = nullptr;

std::wstring RecentMotionsFilePath(MMDApp& app) {
    return SettingsFilePath(app.ExeDir(), L"recent_motions.txt");
}

void LoadRecentMotions(MMDApp& app) {
    if (g_recentMotionsLoaded)
        return;
    g_recentMotionsLoaded = true;
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, RecentMotionsFilePath(app).c_str(), L"rb") != 0 || !stream)
        return;
    char line[1024];
    while (std::fgets(line, sizeof(line), stream) && g_recentMotions.size() < kRecentLimit) {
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
        g_recentMotions.push_back(wide);
    }
    std::fclose(stream);
}

void SaveRecentMotions(MMDApp& app) {
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, RecentMotionsFilePath(app).c_str(), L"wb") != 0 || !stream)
        return;
    for (const auto& path : g_recentMotions) {
        const int size = WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, nullptr, 0, nullptr,
                                             nullptr);
        if (size <= 1)
            continue;
        std::string utf8(static_cast<std::size_t>(size - 1), '\0');
        WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, utf8.data(), size, nullptr, nullptr);
        std::fwrite(utf8.data(), 1, utf8.size(), stream);
        std::fputc('\n', stream);
    }
    std::fclose(stream);
}

// Label: file name plus up to two parent directory levels,
// e.g. grandparent\parent\file.vmd.
std::wstring RecentMotionLabel(const std::wstring& path) {
    std::wstring label = path;
    std::size_t cut = std::wstring::npos;
    std::size_t searchEnd = path.size();
    for (int level = 0; level < 3; ++level) {
        const std::size_t slash = path.find_last_of(L"\\/", searchEnd - 1);
        if (slash == std::wstring::npos || slash == 0) {
            cut = std::wstring::npos;
            break;
        }
        cut = slash + 1;
        searchEnd = slash;
    }
    if (cut != std::wstring::npos)
        label = path.substr(cut);
    for (std::size_t pos = 0; (pos = label.find(L'&', pos)) != std::wstring::npos; pos += 2)
        label.insert(pos, 1, L'&');
    return label;
}
} // namespace

void RefreshRecentMotionsMenu(MMDApp& app) {
    LoadRecentMotions(app);
    HMENU menu = GetMenu(app.MainWindow());
    if (!menu)
        return;
    HMENU fileMenu = GetSubMenu(menu, 0);
    if (!fileMenu)
        return;
    if (g_recentMotionsMenu) {
        for (int i = GetMenuItemCount(fileMenu) - 1; i >= 0; --i) {
            if (GetSubMenu(fileMenu, i) == g_recentMotionsMenu)
                RemoveMenu(fileMenu, static_cast<UINT>(i), MF_BYPOSITION);
        }
        DestroyMenu(g_recentMotionsMenu);
        g_recentMotionsMenu = nullptr;
    }
    g_recentMotionsMenu = CreatePopupMenu();
    if (g_recentMotions.empty()) {
        AppendMenuW(g_recentMotionsMenu, MF_STRING | MF_GRAYED, 0,
                    app.EnglishUI() ? L"(none)" : L"(なし)");
    } else {
        for (std::size_t i = 0; i < g_recentMotions.size() && i < kRecentLimit; ++i) {
            const bool exists =
                GetFileAttributesW(g_recentMotions[i].c_str()) != INVALID_FILE_ATTRIBUTES;
            AppendMenuW(g_recentMotionsMenu, MF_STRING | (exists ? 0 : MF_GRAYED),
                        MDS_CMD_RECENT_MOTION_FIRST + static_cast<UINT>(i),
                        RecentMotionLabel(g_recentMotions[i]).c_str());
        }
    }
    // Insert right after モーション読込（リターゲット） (375), else after
    // モーションデータ読込 (209), else at the end.
    int insertPos = GetMenuItemCount(fileMenu);
    for (int i = 0; i < GetMenuItemCount(fileMenu); ++i) {
        if (GetMenuItemID(fileMenu, i) == MDS_CMD_LOAD_MOTION_RETARGET) {
            insertPos = i + 1;
            break;
        }
        if (GetMenuItemID(fileMenu, i) == MDS_CMD_LOAD_MOTION)
            insertPos = i + 1;
    }
    InsertMenuW(fileMenu, static_cast<UINT>(insertPos), MF_BYPOSITION | MF_POPUP,
                reinterpret_cast<UINT_PTR>(g_recentMotionsMenu),
                app.EnglishUI() ? L"Recent motions" : L"最近読み込んだモーション");
    DarkenMenus(&app); // convert the rebuilt submenu to dark owner-draw
}

void AddRecentMotion(MMDApp& app, const wchar_t* path) {
    if (!path || !*path)
        return;
    LoadRecentMotions(app);
    g_recentMotions.erase(
        std::remove_if(g_recentMotions.begin(), g_recentMotions.end(),
                       [&](const std::wstring& item) { return _wcsicmp(item.c_str(), path) == 0; }),
        g_recentMotions.end());
    g_recentMotions.insert(g_recentMotions.begin(), std::wstring(path));
    if (g_recentMotions.size() > kRecentLimit)
        g_recentMotions.resize(kRecentLimit);
    SaveRecentMotions(app);
    RefreshRecentMotionsMenu(app);
}

void OpenRecentMotion(MMDApp& app, int index) {
    LoadRecentMotions(app);
    if (index < 0 || static_cast<std::size_t>(index) >= g_recentMotions.size())
        return;
    const std::wstring path = g_recentMotions[static_cast<std::size_t>(index)];
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        g_recentMotions.erase(g_recentMotions.begin() + index);
        SaveRecentMotions(app);
        RefreshRecentMotionsMenu(app);
        if (app.EnglishUI())
            MessageBoxA(app.MainWindow(), "The file no longer exists.", "recent motions",
                        MB_OK | MB_TOPMOST);
        else
            JapaneseMessage(app, L"ファイルが見つかりません。",
                            L"最近読み込んだモーション", MB_OK | MB_TOPMOST);
        return;
    }
    // Normal motion load (same as モーションデータ読込).
    LoadVmdMotion(app, path.c_str());
    app.SceneModified() = 1;
    app.PhysicsResetPending() = 1;
    AddRecentMotion(app, path.c_str());
}
} // namespace mikudancestudio::files
