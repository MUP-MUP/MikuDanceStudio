#pragma once
// User settings live in %APPDATA%\MikuDanceStudio so they survive
// replacing the application folder with a new build. On first use a
// file is migrated (copied) from the legacy Data\ folder next to the
// exe when present. Data\ itself (MMDxShow.dll etc.) is untouched.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <string>

namespace mikudancestudio {

inline std::wstring SettingsFolder(const wchar_t* exeDir) {
    wchar_t appData[MAX_PATH] = {};
    const DWORD length =
        GetEnvironmentVariableW(L"APPDATA", appData, static_cast<DWORD>(_countof(appData)));
    std::wstring folder;
    if (length > 0 && length < _countof(appData)) {
        folder = appData;
        if (!folder.empty() && folder.back() != L'\\')
            folder += L'\\';
        folder += L"MikuDanceStudio\\";
    } else {
        // No APPDATA (should not happen): fall back to the legacy spot.
        folder = exeDir ? exeDir : L"";
        folder += L"Data\\";
    }
    CreateDirectoryW(folder.c_str(), nullptr);
    return folder;
}

inline std::wstring SettingsFilePath(const wchar_t* exeDir, const wchar_t* name) {
    const std::wstring path = SettingsFolder(exeDir) + name;
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES && exeDir) {
        const std::wstring legacy = std::wstring(exeDir) + L"Data\\" + name;
        if (legacy != path)
            CopyFileW(legacy.c_str(), path.c_str(), TRUE); // migrate once
    }
    return path;
}

} // namespace mikudancestudio
