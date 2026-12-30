// Embedded Lua scripting (see docs/script_api.md).
// Scripts run on the UI thread from スクリプト > スクリプト読み込み.
// The full standard library (including io/os) is available: these are
// the user's own local scripts, same trust level as any local program.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
}

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/ported_funcs.hpp"

namespace mikudancestudio {
namespace {

MMDApp* AppFromLua(lua_State* lua) {
    lua_getfield(lua, LUA_REGISTRYINDEX, "mmd_app");
    auto* app = static_cast<MMDApp*>(lua_touserdata(lua, -1));
    lua_pop(lua, 1);
    return app;
}

std::wstring Utf8ToWide(const char* text) {
    if (!text)
        return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
    if (size <= 1)
        return {};
    std::wstring wide(static_cast<std::size_t>(size - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text, -1, wide.data(), size);
    return wide;
}

std::string WideToUtf8(const wchar_t* text) {
    if (!text)
        return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1)
        return {};
    std::string utf8(static_cast<std::size_t>(size - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8.data(), size, nullptr, nullptr);
    return utf8;
}

// Model/bone/morph names are stored as Shift_JIS char arrays.
std::string SjisToUtf8(const char* text, std::size_t capacity) {
    char buffer[64] = {};
    std::size_t length = 0;
    while (length < capacity && text[length] != '\0')
        ++length;
    if (length >= sizeof(buffer))
        length = sizeof(buffer) - 1;
    std::memcpy(buffer, text, length);
    const int size = MultiByteToWideChar(932, 0, buffer, -1, nullptr, 0);
    if (size <= 1)
        return buffer;
    std::wstring wide(static_cast<std::size_t>(size - 1), L'\0');
    MultiByteToWideChar(932, 0, buffer, -1, wide.data(), size);
    return WideToUtf8(wide.c_str());
}

std::vector<mdl::ModelRecord*> LoadedModels(MMDApp& app) {
    std::vector<mdl::ModelRecord*> models;
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        if (auto* model = app.ModelSlot(slot))
            models.push_back(model);
    }
    return models;
}

mdl::ModelRecord* ModelAt(MMDApp& app, lua_State* lua, int arg) {
    const auto models = LoadedModels(app);
    const lua_Integer index = luaL_checkinteger(lua, arg); // 1-based
    if (index < 1 || index > static_cast<lua_Integer>(models.size()))
        return nullptr;
    return models[static_cast<std::size_t>(index - 1)];
}

std::string ModelName(mdl::ModelRecord& model) {
    if (model.pmxTextBuffers[0] && model.pmxTextBuffers[0][0] != L'\0')
        return WideToUtf8(model.pmxTextBuffers[0]);
    return SjisToUtf8(model.name, sizeof(model.name));
}

int FindBone(mdl::ModelRecord& model, const char* name) {
    for (std::uint32_t i = 0; i < model.boneCount; ++i) {
        if (SjisToUtf8(model.boneTable[i].name, sizeof(model.boneTable[i].name)) == name ||
            SjisToUtf8(model.boneTable[i].nameEn, sizeof(model.boneTable[i].nameEn)) == name)
            return static_cast<int>(i);
    }
    return -1;
}

int FindMorph(mdl::ModelRecord& model, const char* name) {
    for (std::uint32_t i = 0; i < model.morphCount; ++i) {
        if (SjisToUtf8(model.morphs[i].name, sizeof(model.morphs[i].name)) == name ||
            SjisToUtf8(model.morphs[i].nameEn, sizeof(model.morphs[i].nameEn)) == name)
            return static_cast<int>(i);
    }
    return -1;
}

int LuaMessage(lua_State* lua) {
    MMDApp* app = AppFromLua(lua);
    const char* text = luaL_checkstring(lua, 1);
    MessageBoxW(app->MainWindow(), Utf8ToWide(text).c_str(), L"Script",
                MB_OK | MB_TOPMOST);
    return 0;
}

int LuaFrame(lua_State* lua) {
    lua_pushinteger(lua, AppFromLua(lua)->CurrentFrame());
    return 1;
}

int LuaSetFrame(lua_State* lua) {
    MMDApp* app = AppFromLua(lua);
    lua_Integer frame = luaL_checkinteger(lua, 1);
    if (frame < 0)
        frame = 0;
    app->CurrentFrame() = static_cast<std::int32_t>(frame);
    for (auto* model : LoadedModels(*app))
        SeekModelFrame(*model, app->CurrentFrame(), app->PlaybackPhysicsMode());
    PanelPaint(app);
    PostViewRefresh(app);
    return 0;
}

int LuaModelCount(lua_State* lua) {
    lua_pushinteger(lua, static_cast<lua_Integer>(LoadedModels(*AppFromLua(lua)).size()));
    return 1;
}

int LuaModelName(lua_State* lua) {
    MMDApp* app = AppFromLua(lua);
    mdl::ModelRecord* model = ModelAt(*app, lua, 1);
    if (!model)
        return luaL_error(lua, "model index out of range");
    const std::string name = ModelName(*model);
    lua_pushlstring(lua, name.data(), name.size());
    return 1;
}

int LuaSelectedBone(lua_State* lua) {
    MMDApp* app = AppFromLua(lua);
    mdl::ModelRecord* model = app->SelectedModel();
    if (!model || model->selectedBone < 0 ||
        model->selectedBone >= static_cast<std::int32_t>(model->boneCount)) {
        lua_pushnil(lua);
        return 1;
    }
    const std::string name = SjisToUtf8(model->boneTable[model->selectedBone].name,
                                        sizeof(model->boneTable[model->selectedBone].name));
    lua_pushlstring(lua, name.data(), name.size());
    lua_pushinteger(lua, model->selectedBone + 1); // 1-based bone index
    return 2;
}

int LuaRegisterBoneKey(lua_State* lua) {
    MMDApp* app = AppFromLua(lua);
    mdl::ModelRecord* model = ModelAt(*app, lua, 1);
    if (!model)
        return luaL_error(lua, "model index out of range");
    const char* boneName = luaL_checkstring(lua, 2);
    const lua_Integer frame = luaL_optinteger(lua, 3, app->CurrentFrame());
    const int bone = FindBone(*model, boneName);
    if (bone < 0)
        return luaL_error(lua, "bone not found: %s", boneName);
    // Open an undo entry first: RegisterBonePoseAtFrame appends the
    // displaced keys to the current entry, which must be this edit's.
    BeginModelKeyUndo(*model, static_cast<int>(frame < 0 ? 0 : frame), 1, false, false);
    RegisterBonePoseAtFrame(model, bone, static_cast<std::uint32_t>(frame < 0 ? 0 : frame),
                            app->PlaybackPhysicsMode());
    app->SceneModified() = 1;
    PanelPaint(app);
    lua_pushboolean(lua, 1);
    return 1;
}

int LuaRegisterMorphKey(lua_State* lua) {
    MMDApp* app = AppFromLua(lua);
    mdl::ModelRecord* model = ModelAt(*app, lua, 1);
    if (!model)
        return luaL_error(lua, "model index out of range");
    const char* morphName = luaL_checkstring(lua, 2);
    const lua_Integer frame = luaL_optinteger(lua, 3, app->CurrentFrame());
    const int morph = FindMorph(*model, morphName);
    if (morph < 0)
        return luaL_error(lua, "morph not found: %s", morphName);
    BeginModelKeyUndo(*model, static_cast<int>(frame < 0 ? 0 : frame), 0, true, false);
    RegisterMorphKeyCurrent(model, morph, static_cast<int>(frame < 0 ? 0 : frame));
    app->SceneModified() = 1;
    PanelPaint(app);
    lua_pushboolean(lua, 1);
    return 1;
}

template <typename Key> lua_Integer CountSelectedGlobalKeys(const Key* keys) {
    lua_Integer count = 0;
    if (!keys)
        return 0;
    for (std::size_t i = 0; i < mdl::kTimelineKeyCapacity; ++i)
        count += keys[i].selected != 0;
    return count;
}

template <typename Key>
lua_Integer CountSelectedModelKeys(const Key* keys, std::size_t capacity) {
    lua_Integer count = 0;
    if (!keys)
        return 0;
    for (std::size_t i = 0; i < capacity; ++i)
        count += keys[i].allocated != 0;
    return count;
}

// Mirrors DeleteMarkedKeyframes' scope: global tracks in camera mode,
// otherwise the selected model's bone/morph/display keys.
lua_Integer SelectedKeyCount(MMDApp& app) {
    if (app.CameraMode()) {
        lua_Integer count = CountSelectedGlobalKeys(app.CameraKeys()) +
                            CountSelectedGlobalKeys(app.LightKeys()) +
                            CountSelectedGlobalKeys(app.ShadowKeys()) +
                            CountSelectedGlobalKeys(app.GravityKeys());
        for (int slot = 0; slot < mdl::kAccessorySlotCount; ++slot)
            count += CountSelectedGlobalKeys(app.AccessoryKeys(slot));
        return count;
    }
    mdl::ModelRecord* model = app.SelectedModel();
    if (!model)
        return 0;
    return CountSelectedModelKeys(model->boneKeys, mdl::kBoneKeyCapacity) +
           CountSelectedModelKeys(model->morphKeys, mdl::kMorphKeyCapacity) +
           CountSelectedModelKeys(model->displayKeys, mdl::kDisplayKeyCapacity);
}

int LuaSelectedKeyCount(lua_State* lua) {
    lua_pushinteger(lua, SelectedKeyCount(*AppFromLua(lua)));
    return 1;
}

int LuaDeleteSelectedKeys(lua_State* lua) {
    MMDApp* app = AppFromLua(lua);
    const lua_Integer count = SelectedKeyCount(*app);
    if (count > 0) {
        // Same path as the Delete key / delete-frames button, including
        // its undo snapshot (model keys, or global tracks in camera mode).
        DeleteMarkedKeyframes(app);
        app->SceneModified() = 1;
        PanelPaint(app);
        PostViewRefresh(app);
    }
    lua_pushinteger(lua, count);
    return 1;
}

int LuaExportAlembic(lua_State* lua) {
    // Opens the usual range dialog + file dialog.
    ExportAlembic(AppFromLua(lua));
    return 0;
}

const luaL_Reg kMmdFunctions[] = {
    {"message", LuaMessage},
    {"frame", LuaFrame},
    {"set_frame", LuaSetFrame},
    {"model_count", LuaModelCount},
    {"model_name", LuaModelName},
    {"selected_bone", LuaSelectedBone},
    {"register_bone_key", LuaRegisterBoneKey},
    {"register_morph_key", LuaRegisterMorphKey},
    {"selected_key_count", LuaSelectedKeyCount},
    {"delete_selected_keys", LuaDeleteSelectedKeys},
    {"export_alembic", LuaExportAlembic},
    {nullptr, nullptr},
};

} // namespace

void RunLuaScript(MMDApp* app, const wchar_t* path) {
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, path, L"rb") != 0 || !stream) {
        MessageBoxW(app->MainWindow(), L"スクリプトを開けませんでした。", L"Script",
                    MB_OK | MB_ICONWARNING | MB_TOPMOST);
        return;
    }
    std::string source;
    char buffer[8192];
    std::size_t read = 0;
    while ((read = std::fread(buffer, 1, sizeof(buffer), stream)) > 0)
        source.append(buffer, read);
    std::fclose(stream);
    if (source.size() >= 3 && static_cast<unsigned char>(source[0]) == 0xEF &&
        static_cast<unsigned char>(source[1]) == 0xBB &&
        static_cast<unsigned char>(source[2]) == 0xBF)
        source.erase(0, 3); // UTF-8 BOM

    lua_State* lua = luaL_newstate();
    if (!lua)
        return;
    luaL_openlibs(lua);
    lua_pushlightuserdata(lua, app);
    lua_setfield(lua, LUA_REGISTRYINDEX, "mmd_app");
    luaL_newlib(lua, kMmdFunctions);
    lua_setglobal(lua, "mmd");

    const std::string chunkName = "@" + WideToUtf8(path);
    int status = luaL_loadbuffer(lua, source.data(), source.size(), chunkName.c_str());
    if (status == LUA_OK)
        status = lua_pcall(lua, 0, 0, 0);
    if (status != LUA_OK) {
        const char* message = lua_tostring(lua, -1);
        MessageBoxW(app->MainWindow(),
                    Utf8ToWide(message ? message : "unknown script error").c_str(),
                    L"Script error", MB_OK | MB_ICONWARNING | MB_TOPMOST);
    }
    lua_close(lua);
    PanelPaint(app);
    PostViewRefresh(app);
}

} // namespace mikudancestudio
