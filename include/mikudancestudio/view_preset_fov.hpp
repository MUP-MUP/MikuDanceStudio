#pragma once
// FOV applied by viewpoint presets (front/back/top/...), persisted in
// %APPDATA%\MikuDanceStudio\view_preset_fov.txt. Default 30.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <string>
namespace mikudancestudio {
inline float& ViewPresetFov() { static float v=30.0f; return v; }
inline std::wstring ViewPresetFovPath(){
 wchar_t d[MAX_PATH]={}; DWORD n=GetEnvironmentVariableW(L"APPDATA",d,MAX_PATH);
 if(!n||n>=MAX_PATH) return {};
 std::wstring f=d; if(!f.empty()&&f.back()!=L'\\') f+=L'\\';
 f+=L"MikuDanceStudio\\"; CreateDirectoryW(f.c_str(),nullptr);
 return f+L"view_preset_fov.txt";
}
inline void LoadViewPresetFov(){
 static bool loaded=false; if(loaded) return; loaded=true;
 auto p=ViewPresetFovPath(); if(p.empty()) return;
 FILE* s=nullptr; if(_wfopen_s(&s,p.c_str(),L"rt")!=0||!s) return;
 float v=30.0f; if(fwscanf_s(s,L"%f",&v)==1) ViewPresetFov()=std::clamp(v,1.0f,125.0f);
 fclose(s);
}
inline void SaveViewPresetFov(){
 auto p=ViewPresetFovPath(); if(p.empty()) return;
 FILE* s=nullptr; if(_wfopen_s(&s,p.c_str(),L"wt")!=0||!s) return;
 fwprintf(s,L"%.1f\n",ViewPresetFov()); fclose(s);
}
} // namespace mikudancestudio
