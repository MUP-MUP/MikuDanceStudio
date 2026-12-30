#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <new>
#include <optional>
#include <set>
#include <type_traits>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "mikudancestudio/clipboard_layout.hpp"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/motion_files.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "../model/bone_name_lookup.hpp"
#include "../model/interpolation_curve.hpp"
#include "../model/selected_keys.hpp"
#include "../window/edit_history.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "vmd_format.hpp"

#include "file_error.hpp"

namespace mikudancestudio {
namespace {

const char kJpTitleMotionLoad[] = "\x83\x82\x81\x5b\x83\x56\x83\x87\x83\x93\x83\x66\x81\x5b\x83\x5e"
                                  "\x93\xc7\x8d\x9e";
const char kJpNotVmd[] = "\x82\xb1\x82\xcc\x83\x74\x83\x40\x83\x43\x83\x8b\x82\xcd\x20Vocaloid "
                         "Motion Data file \x82\xc5\x82\xcd\x82\xa0\x82\xe8\x82\xdc\x82\xb9"
                         "\x82\xf1";
const char kJpNoCamLight[] = "\x82\xb1\x82\xcc\x83\x82\x81\x5b\x83\x56\x83\x87\x83\x93\x83\x66"
                             "\x81\x5b\x83\x5e\x82\xc9\x82\xcd\x83\x4a\x83\x81\x83\x89\x81\x45"
                             "\x8f\xc6\x96\xbe\x82\xcc\x83\x66\x81\x5b\x83\x5e\x82\xcd\x82\xa0"
                             "\x82\xe8\x82\xdc\x82\xb9\x82\xf1";
const char kJpIsCamLight[] = "\x82\xb1\x82\xcc\x83\x82\x81\x5b\x83\x56\x83\x87\x83\x93\x83\x66"
                             "\x81\x5b\x83\x5e\x82\xcd\x83\x4a\x83\x81\x83\x89\x81\x45\x8f\xc6"
                             "\x96\xbe\x97p\x82\xcc\x83\x66\x81\x5b\x83\x5e\x82\xc5\x82\xb7\n\n"
                             "\x83\x4a\x83\x81\x83\x89\x95\xd2\x8f\x57\x83\x82\x81\x5b\x83\x68"
                             "\x82\xc5\x93\xc7\x82\xdd\x8d\x9e\x82\xf1\x82\xc5\x89\xba\x82\xb3"
                             "\x82\xa2";
const char kJpNoCamLightShadow[] =
    "\x82\xb1\x82\xcc\x83\x82\x81\x5b\x83\x56\x83\x87\x83\x93\x83\x66"
    "\x81\x5b\x83\x5e\x82\xc9\x82\xcd\x81\x41\x83\x4a\x83\x81\x83\x89"
    "\x81\x45\x8f\xc6\x96\xbe\x81\x45\x83\x5a\x83\x8b\x83\x74\x89\x65"
    "\x82\xcc\x83\x66\x81\x5b\x83\x5e\x82\xcd\x8a\xdc\x82\xdc\x82\xea"
    "\x82\xdc\x82\xb9\x82\xf1";
const char kJpModelMismatch[] = "\x82\xb1\x82\xcc\x83\x74\x83\x40\x83\x43\x83\x8b\x82\xcd\x20%s\x97"
                                "p\x82\xcc\x83\x82\x81\x5b\x83\x56\x83\x87\x83\x93\x83\x66\x81\x5b"
                                "\x83\x5e\x82\xc5\x82\xb7\n\x93\xaf\x82\xb6\x83\x7b\x81\x5b\x83\x93"
                                "\x96\xbc\x82\xcc\x83\x82\x81\x5b\x83\x56\x83\x87\x83\x93\x82\xcc"
                                "\x82\xdd\x82\xf0\x8e\xe6\x82\xe8\x8d\x9e\x82\xde\x8e\x96\x82\xc9"
                                "\x82\xc8\x82\xe8\x82\xdc\x82\xb7\n\x91\xb1\x8d\x73\x82\xb5\x82\xdc"
                                "\x82\xb7\x82\xa9\x81\x48";

class MotionReader {
public:
    explicit MotionReader(const wchar_t* path) : file(path, std::ios::binary | std::ios::ate) {
        if (file) {
            const std::streamoff length = file.tellg();
            if (length < 0) {
                file.setstate(std::ios::failbit);
                return;
            }
            remaining = static_cast<std::uint64_t>(length);
            file.seekg(0);
        }
    }

    bool IsOpen() const { return file.good(); }
    bool AtEnd() const { return remaining == 0; }

    bool ReadBytes(void* data, std::size_t bytes) {
        if (bytes > remaining || !file.read(static_cast<char*>(data), bytes))
            return false;
        remaining -= bytes;
        return true;
    }

    template <class T> bool Read(T& value) { return ReadBytes(&value, sizeof value); }

    template <class T> bool ReadArray(std::vector<T>& records, std::uint32_t count) {
        if (count > remaining / sizeof(T) || count > records.max_size())
            return false;
        records.resize(count);
        return count == 0 || ReadBytes(records.data(), count * sizeof(T));
    }

    template <class T> bool ReadTrack(std::vector<T>& records) {
        std::uint32_t count;
        return Read(count) && ReadArray(records, count);
    }

    template <class T> bool SkipTrack() {
        std::uint32_t count;
        if (!Read(count) || count > remaining / sizeof(T))
            return false;
        const auto bytes = static_cast<std::uint64_t>(count) * sizeof(T);
        remaining -= bytes;
        return static_cast<bool>(file.seekg(bytes, std::ios::cur));
    }

private:
    std::ifstream file;
    std::uint64_t remaining = 0;
};

template <class Frame, class Register>
void RegisterTrack(MMDApp& app, const std::vector<Frame>& frames, Register registerKey) {
    // A full track stops accepting records, including later overwrites.
    // The next track has its own capacity and still loads.
    for (const auto& frame : frames)
        if (!registerKey(&app, frame.ToKey()))
            break;
}

template <class Camera> bool LoadSceneTracks(MMDApp& app, MotionReader& file) {
    // Validate the complete input before changing the timeline. Keep V1 records
    // in their original format until the individual key is registered.
    std::vector<Camera> cameras;
    std::vector<vmd::LightFrame> lights;
    std::vector<vmd::ShadowFrame> shadows;
    if (!file.ReadTrack(cameras) || (!file.AtEnd() && !file.ReadTrack(lights)))
        return false;
    if constexpr (std::is_same_v<Camera, vmd::CameraFrame>) {
        if (!file.AtEnd() && !file.ReadTrack(shadows))
            return false;
    }

    editor::PushGlobalKeyUndo(app);
    RegisterTrack(app, cameras, RegisterCameraKey);
    RegisterTrack(app, lights, RegisterLightKey);
    RegisterTrack(app, shadows, RegisterSelfShadowKey);
    return true;
}

struct DisplayKey {
    vmd::DisplayFrame frame;
    std::vector<mdl::IkClipboardState> states;
};

struct RetargetMap {
    std::unordered_map<std::string, int> bones;  // source name -> bone index
    std::unordered_map<std::string, int> morphs; // source name -> morph index
};

struct ModelMotion {
    std::vector<vmd::BoneFrame> bones;
    std::vector<vmd::MorphFrame> morphs;
    // Only a present display track resets the display-key search cursor.
    std::optional<std::vector<DisplayKey>> displays;

    bool Read(MotionReader& file);
    void Apply(MMDApp& app, mdl::ModelRecord& model, const vmd::Header& header,
               const RetargetMap* retarget = nullptr) const;
};

bool ModelMotion::Read(MotionReader& file) {
    if (!file.ReadTrack(bones) || !file.ReadTrack(morphs))
        return false;

    // The model importer consumes only the three counts here, even for mixed files.
    std::uint32_t count;
    for (int i = 0; i < 3; ++i) {
        if (file.AtEnd())
            return true;
        if (!file.Read(count))
            return false;
    }
    if (file.AtEnd())
        return true;
    if (!file.Read(count))
        return false;
    displays.emplace();
    for (std::uint32_t i = 0; i < count; ++i) {
        DisplayKey key;
        if (!file.Read(key.frame))
            return false;
        if (key.frame.ikCount > vmd::kMaxIkStates)
            break;
        if (!file.ReadArray(key.states, key.frame.ikCount))
            return false;
        for (auto& state : key.states)
            state.enabled = state.enabled != 0;
        displays->push_back(std::move(key));
    }
    return true;
}

void ModelMotion::Apply(MMDApp& app, mdl::ModelRecord& model, const vmd::Header& header,
                        const RetargetMap* retarget) const {
    const int offset = app.CurrentFrame();
    // Retarget replacement: ALL existing keys on a mapped target are
    // removed before registering (every frame, including the root/first
    // key, which is reset to its default below), so e.g. VMD \u30422 fully
    // replaces the model's \u3042 track. Slots are collected first; bone
    // slots join the same undo entry below and morph tracks are
    // snapshotted whole by BeginModelKeyUndo.
    std::vector<std::uint32_t> deleteBoneSlots;
    std::vector<std::uint32_t> deleteMorphSlots;
    std::vector<int> resetBoneRoots;
    std::vector<int> resetMorphRoots;
    if (retarget) {
        const auto collectAll = [&](auto* keys, std::uint32_t root,
                                    std::vector<std::uint32_t>& out) {
            for (std::uint32_t slot = keys[root].next; slot != 0;) {
                const std::uint32_t next = keys[slot].next;
                out.push_back(slot);
                slot = next;
            }
        };
        std::set<int> boneTargets, morphTargets;
        for (const auto& [name, target] : retarget->bones)
            boneTargets.insert(target);
        for (const auto& [name, target] : retarget->morphs)
            morphTargets.insert(target);
        for (const int target : boneTargets) {
            collectAll(model.boneKeys, static_cast<std::uint32_t>(target),
                       deleteBoneSlots);
            resetBoneRoots.push_back(target);
        }
        for (const int target : morphTargets) {
            collectAll(model.morphKeys, static_cast<std::uint32_t>(target),
                       deleteMorphSlots);
            resetMorphRoots.push_back(target);
        }
    }
    // One undo entry for the whole motion: bone keys per displaced slot,
    // morph/display tracks snapshotted whole.
    BeginModelKeyUndo(model, offset,
                      bones.size() + deleteBoneSlots.size() + resetBoneRoots.size(),
                      !morphs.empty() || !deleteMorphSlots.empty() ||
                          !resetMorphRoots.empty(),
                      displays.has_value() && !displays->empty());
    const auto unlink = [](auto* keys, std::uint32_t slot) {
        auto& key = keys[slot];
        if (key.previous != 0)
            keys[key.previous].next = key.next;
        if (key.next != 0)
            keys[key.next].previous = key.previous;
        key.frame = 0;
        key.previous = 0;
        key.next = 0;
        key.allocated = 0;
    };
    for (const auto slot : deleteBoneSlots) {
        AppendBoneKeyToUndo(&model, static_cast<int>(slot));
        AppendBoneKeyToUndo(&model, static_cast<int>(model.boneKeys[slot].previous));
        AppendBoneKeyToUndo(&model, static_cast<int>(model.boneKeys[slot].next));
    }
    for (const int root : resetBoneRoots)
        AppendBoneKeyToUndo(&model, root);
    for (const auto slot : deleteBoneSlots)
        unlink(model.boneKeys, slot);
    for (const auto slot : deleteMorphSlots)
        unlink(model.morphKeys, slot);
    // Replace the root/first key too: reset it to the load-time default
    // (frame 0, zero position, identity rotation / zero morph value).
    // A source key landing on frame 0+offset overwrites it on register.
    for (const int root : resetBoneRoots) {
        auto& key = model.boneKeys[root];
        key.frame = 0;
        key.previous = 0;
        key.next = 0;
        mdl::ResetBoneInterpolation(key);
        key.position[0] = key.position[1] = key.position[2] = 0.f;
        key.rotation[0] = key.rotation[1] = key.rotation[2] = 0.f;
        key.rotation[3] = 1.f;
        key.physicsDisabled = 0;
    }
    for (const int root : resetMorphRoots) {
        auto& key = model.morphKeys[root];
        key.frame = 0;
        key.previous = 0;
        key.next = 0;
        key.value = 0.f;
    }
    mdl::ClearModelKeySelection(model);

    // Resolve names through local indexes: a linear name scan per record
    // is O(records x bones/morphs) on large motions. Unmatched names are
    // skipped, as RegisterBoneKey/RegisterMorphKeyFromRecord did.
    const auto boneIndex = bones.empty() ? mdl::NameIndex{} : mdl::BuildBoneNameIndex(model);
    ResetBoneKeyCursor(&model);
    for (const auto& frame : bones) {
        mdl::BoneClipboardRecord key{};
        header.CopyBoneName(key.name, frame.name);
        key.frame = frame.frame;
        std::memcpy(key.position, frame.position, sizeof key.position);
        std::memcpy(key.rotation, frame.rotation, sizeof key.rotation);
        key.physicsDisabled = frame.PhysicsDisabled();
        frame.DecodeControls(key.interpolation);
        int bone = mdl::FindInNameIndex(boneIndex, key.name);
        if (bone < 0 && retarget) {
            const auto it = retarget->bones.find(key.name);
            if (it != retarget->bones.end())
                bone = it->second;
        }
        if (bone >= 0 && !RegisterBoneKeyAt(&model, key, offset, bone))
            break;
    }

    const auto morphIndex = morphs.empty() ? mdl::NameIndex{} : mdl::BuildMorphNameIndex(model);
    ResetMorphKeyCursor(&model);
    for (const auto& frame : morphs) {
        mdl::MorphClipboardRecord key{};
        vmd::Header::CopyName(key.name, frame.name);
        key.frame = frame.frame;
        key.value = std::isfinite(frame.value) ? frame.value : 0.f;
        int morph = mdl::FindInNameIndex(morphIndex, key.name);
        if (morph < 0 && retarget) {
            const auto it = retarget->morphs.find(key.name);
            if (it != retarget->morphs.end())
                morph = it->second;
        }
        if (morph >= 0 && !RegisterMorphKeyAt(&model, key, offset, morph))
            break;
    }
    app.LastRegisteredFrame() = std::max(app.LastRegisteredFrame(), model.maxFrame);

    if (displays) {
        ResetDisplayKeyCursor(&model);
        for (const auto& key : *displays) {
            if (!RegisterDisplayKeyFromRecord(
                    &model, static_cast<int>(key.frame.frame), key.frame.visible != 0,
                    static_cast<int>(key.states.size()), key.states.data(), 0, nullptr, offset))
                break;
        }
        app.LastRegisteredFrame() = std::max(app.LastRegisteredFrame(), model.maxFrame);
    }
}

bool ConfirmTarget(MMDApp& app, const char* target, bool legacy) {
    const bool english = app.EnglishUI() != 0;
    const char* title = english ? "load motion data" : kJpTitleMotionLoad;
    const bool camera = std::strcmp(target, vmd::kCameraLightName) == 0;
    if (app.CameraMode()) {
        if (legacy || camera)
            return true;
        MessageBoxA(app.MainWindow(),
                    english ? "This motion file has not cammera,light,shadow data."
                            : kJpNoCamLightShadow,
                    title, MB_OK);
        return false;
    }
    if (!app.SelectedModel())
        return false;
    if (std::strcmp(target, app.SelectedModel()->name) == 0)
        return true;
    if (camera) {
        MessageBoxA(app.MainWindow(),
                    english ? "This motion data if camera/light data !!" : kJpIsCamLight, title,
                    MB_OK);
        return false;
    }
    char message[256];
    sprintf_s(message,
              english ? "This motion file is the data for '%s'.\n"
                        "You can regist the motion only same bone name.\n"
                        "Are you OK?"
                      : kJpModelMismatch,
              target);
    return MessageBoxA(app.MainWindow(), message, title, MB_OKCANCEL) == IDOK;
}

// ---- モーション読込（リターゲット） ----
// Lists VMD bone/morph tracks with no same-name track on the selected
// model; each row maps the source track to a target bone/morph (or
// 読み込まない). Similar names are pre-selected (あ2 -> あ). Matched
// tracks load as usual; mapped tracks replace the target's existing
// keys inside the source range. One undo entry for the whole load.
struct RetargetRow {
    bool morph = false;
    std::string source; // SJIS
    int count = 0;
    std::uint32_t first = 0, last = 0;
    int suggested = -1; // target index or -1
    HWND combo = nullptr;
};
struct RetargetDialogState {
    MMDApp* app = nullptr;
    std::vector<RetargetRow>* rows = nullptr;
    int scroll = 0;
    bool accepted = false;
};
std::wstring SjisWide(const std::string& sjis) {
    if (sjis.empty())
        return {};
    const int size = MultiByteToWideChar(932, 0, sjis.c_str(), -1, nullptr, 0);
    if (size <= 1)
        return std::wstring(sjis.begin(), sjis.end());
    std::wstring wide(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(932, 0, sjis.c_str(), -1, wide.data(), size);
    wide.resize(static_cast<std::size_t>(size - 1));
    return wide;
}
int SuggestTarget(const std::string& source,
                  const std::vector<std::string>& targets) {
    // Strip trailing digits / separators: あ2 -> あ, arm_L1 -> arm_L.
    std::string base = source;
    while (!base.empty() &&
           (std::isdigit(static_cast<unsigned char>(base.back())) ||
            base.back() == '_' || base.back() == ' ' || base.back() == '-'))
        base.pop_back();
    if (!base.empty() && base != source)
        for (std::size_t i = 0; i < targets.size(); ++i)
            if (targets[i] == base)
                return static_cast<int>(i);
    // Prefix relation, shortest target first (あ -> あ2 style reverse too).
    int best = -1;
    for (std::size_t i = 0; i < targets.size(); ++i) {
        const auto& target = targets[i];
        if (target.empty())
            continue;
        const bool prefix = source.rfind(target, 0) == 0 ||
                            target.rfind(source, 0) == 0;
        if (prefix && (best < 0 || target.size() < targets[best].size()))
            best = static_cast<int>(i);
    }
    return best;
}
void LayoutRetargetRows(HWND hwnd, RetargetDialogState* state) {
    RECT client{};
    GetClientRect(hwnd, &client);
    int y = 44 - state->scroll;
    for (auto& row : *state->rows) {
        if (row.combo)
            MoveWindow(row.combo, 330, y, client.right - 345, 220, TRUE);
        y += 30;
    }
    InvalidateRect(hwnd, nullptr, TRUE);
}
LRESULT CALLBACK RetargetDialogProc(HWND hwnd, UINT message, WPARAM wParam,
                                    LPARAM lParam) {
    auto* state =
        reinterpret_cast<RetargetDialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_CREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        state = static_cast<RetargetDialogState*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        const HINSTANCE instance = create->hInstance;
        const bool english = state->app->EnglishUI() != 0;
        CreateWindowExW(
            0, L"STATIC",
            english ? L"Unmatched tracks: choose a target (replaces ALL its keys)"
                    : L"モデルに無いトラックです。割り当て先を選んでください"
                      L"（割り当て先の既存キーは全て置き換わります）",
            WS_CHILD | WS_VISIBLE, 12, 10, 700, 30, hwnd, nullptr, instance,
            nullptr);
        auto* model = state->app->SelectedModel();
        for (auto& row : *state->rows) {
            row.combo = CreateWindowExW(
                0, L"COMBOBOX", nullptr,
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST |
                    WS_VSCROLL,
                330, 44, 360, 220, hwnd, nullptr, instance, nullptr);
            SendMessageW(row.combo, CB_ADDSTRING, 0,
                         reinterpret_cast<LPARAM>(
                             english ? L"(do not load)" : L"（読み込まない）"));
            const std::uint32_t count =
                row.morph ? model->morphCount : model->boneCount;
            for (std::uint32_t i = 0; i < count; ++i) {
                const char* name =
                    row.morph ? model->morphs[i].name : model->boneTable[i].name;
                SendMessageW(row.combo, CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(SjisWide(name).c_str()));
            }
            SendMessageW(row.combo, CB_SETCURSEL,
                         static_cast<WPARAM>(row.suggested + 1), 0);
        }
        CreateWindowExW(0, L"BUTTON", L"OK",
                        WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON | WS_TABSTOP,
                        520, 8, 80, 26, hwnd,
                        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDOK)),
                        instance, nullptr);
        CreateWindowExW(0, L"BUTTON", english ? L"Cancel" : L"キャンセル",
                        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, 608,
                        8, 80, 26, hwnd,
                        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDCANCEL)),
                        instance, nullptr);
        SCROLLINFO info{};
        info.cbSize = sizeof(info);
        info.fMask = SIF_RANGE | SIF_PAGE;
        info.nMax = static_cast<int>(state->rows->size()) * 30 + 44;
        info.nPage = 520;
        SetScrollInfo(hwnd, SB_VERT, &info, TRUE);
        LayoutRetargetRows(hwnd, state);
        return 0;
    }
    if (!state)
        return DefWindowProcW(hwnd, message, wParam, lParam);
    if (message == WM_PAINT) {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(hwnd, &paint);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(0xE8, 0xE8, 0xEA));
        const bool english = state->app->EnglishUI() != 0;
        int y = 48 - state->scroll;
        for (const auto& row : *state->rows) {
            wchar_t label[256] = {};
            swprintf_s(label, L"%s %s  (%d keys, %u-%u)",
                       row.morph ? (english ? L"[morph]" : L"［モーフ］")
                                 : (english ? L"[bone]" : L"［ボーン］"),
                       SjisWide(row.source).c_str(), row.count, row.first,
                       row.last);
            TextOutW(dc, 12, y, label, static_cast<int>(wcslen(label)));
            y += 30;
        }
        EndPaint(hwnd, &paint);
        return 0;
    }
    if (message == WM_VSCROLL) {
        const int maxScroll =
            std::max(0, static_cast<int>(state->rows->size()) * 30 + 44 - 520);
        switch (LOWORD(wParam)) {
        case SB_LINEUP: state->scroll -= 30; break;
        case SB_LINEDOWN: state->scroll += 30; break;
        case SB_PAGEUP: state->scroll -= 480; break;
        case SB_PAGEDOWN: state->scroll += 480; break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION:
            state->scroll = HIWORD(wParam);
            break;
        }
        state->scroll = std::clamp(state->scroll, 0, maxScroll);
        SetScrollPos(hwnd, SB_VERT, state->scroll, TRUE);
        LayoutRetargetRows(hwnd, state);
        return 0;
    }
    if (message == WM_MOUSEWHEEL) {
        SendMessageW(hwnd, WM_VSCROLL,
                     static_cast<short>(HIWORD(wParam)) > 0 ? SB_LINEUP
                                                        : SB_LINEDOWN,
                     0);
        return 0;
    }
    if (message == WM_COMMAND) {
        if (LOWORD(wParam) == IDOK) {
            // Read choices before the combos are destroyed with the dialog.
            for (auto& row : *state->rows) {
                const LRESULT selected =
                    SendMessageW(row.combo, CB_GETCURSEL, 0, 0);
                row.suggested = selected <= 0
                                    ? -1
                                    : static_cast<int>(selected - 1);
            }
            state->accepted = true;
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
bool ShowRetargetDialog(MMDApp& app, std::vector<RetargetRow>& rows) {
    static bool registered = false;
    const HINSTANCE instance = static_cast<HINSTANCE>(app.HInstance());
    if (!registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = RetargetDialogProc;
        wc.hInstance = instance;
        wc.lpszClassName = L"MdsRetargetDialog";
        wc.hbrBackground = CreateSolidBrush(RGB(0x2B, 0x2B, 0x2E));
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(IDC_ARROW));
        if (!RegisterClassW(&wc))
            return false;
        registered = true;
    }
    RetargetDialogState state;
    state.app = &app;
    state.rows = &rows;
    HWND parent = app.MainWindow();
    RECT parentRect{};
    GetWindowRect(parent, &parentRect);
    HWND dialog = CreateWindowExW(
        WS_EX_DLGMODALFRAME, L"MdsRetargetDialog",
        app.EnglishUI() ? L"Load motion (retarget)"
                        : L"モーション読込（リターゲット）",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VSCROLL,
        parentRect.left + 160, parentRect.top + 120, 720, 560, parent,
        nullptr, instance, &state);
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
bool ReadMotionRetarget(MMDApp& app, const wchar_t* path) {
    if (app.CameraMode() || !app.SelectedModel()) {
        MessageBoxW(app.MainWindow(),
                    app.EnglishUI() ? L"Select a model first."
                                    : L"モデルを選択してください。",
                    app.EnglishUI() ? L"Load motion (retarget)"
                                    : L"モーション読込（リターゲット）",
                    MB_OK);
        return false;
    }
    MotionReader file(path);
    if (!file.IsOpen()) {
        files::ReportFileError(app.MainWindow(), app.EnglishUI(),
                               files::Operation::Open, errno);
        return false;
    }
    vmd::Header header;
    if (!file.Read(header.text))
        return false;
    const bool legacy = header.Legacy();
    if (!legacy && !header.Current()) {
        MessageBoxA(app.MainWindow(),
                    app.EnglishUI() ? "This is not Vocaloid Motion Data file !!"
                                    : kJpNotVmd,
                    app.EnglishUI() ? "load motion file" : kJpTitleMotionLoad,
                    MB_OK);
        return false;
    }
    const auto length =
        legacy ? vmd::kLegacyTargetNameLength : vmd::kTargetNameLength;
    if (!file.ReadBytes(header.text, length))
        return false;
    ModelMotion motion;
    if (!motion.Read(file))
        return false;
    auto* model = app.SelectedModel();
    const auto boneIndex = mdl::BuildBoneNameIndex(*model);
    const auto morphIndex = mdl::BuildMorphNameIndex(*model);
    std::vector<std::string> boneNames, morphNames;
    for (std::uint32_t i = 0; i < model->boneCount; ++i)
        boneNames.emplace_back(model->boneTable[i].name);
    for (std::uint32_t i = 0; i < model->morphCount; ++i)
        morphNames.emplace_back(model->morphs[i].name);
    std::vector<RetargetRow> rows;
    const auto collectRows = [&](bool morph, const auto& frames,
                                 const mdl::NameIndex& index,
                                 const std::vector<std::string>& targets,
                                 auto nameOf) {
        std::map<std::string, RetargetRow> grouped;
        for (const auto& frame : frames) {
            const std::string name = nameOf(frame);
            if (mdl::FindInNameIndex(index, name.c_str()) >= 0)
                continue; // matched: loads as usual
            auto& row = grouped[name];
            if (row.count == 0) {
                row.morph = morph;
                row.source = name;
                row.first = row.last = frame.frame;
                row.suggested = SuggestTarget(name, targets);
            }
            ++row.count;
            row.first = std::min(row.first, frame.frame);
            row.last = std::max(row.last, frame.frame);
        }
        for (auto& [name, row] : grouped)
            rows.push_back(std::move(row));
    };
    collectRows(false, motion.bones, boneIndex, boneNames,
                [&](const vmd::BoneFrame& frame) {
                    char name[30] = {};
                    header.CopyBoneName(name, frame.name);
                    return std::string(name);
                });
    collectRows(true, motion.morphs, morphIndex, morphNames,
                [](const vmd::MorphFrame& frame) {
                    char name[30] = {};
                    vmd::Header::CopyName(name, frame.name);
                    return std::string(name);
                });
    RetargetMap map;
    if (!rows.empty()) {
        if (!ShowRetargetDialog(app, rows))
            return false;
        for (const auto& row : rows) {
            if (row.suggested < 0)
                continue;
            (row.morph ? map.morphs : map.bones)[row.source] =
                row.suggested;
        }
    } else if (MessageBoxW(
                   app.MainWindow(),
                   app.EnglishUI()
                       ? L"All tracks match the model. Load as-is?"
                       : L"対応していないトラックはありません。"
                         L"そのまま読み込みますか？",
                   app.EnglishUI() ? L"Load motion (retarget)"
                                   : L"モーション読込（リターゲット）",
                   MB_OKCANCEL) != IDOK) {
        return false;
    }
    // Warn when several source tracks land on the same target (including
    // a matched track that loads as-is): later keys overwrite earlier
    // ones on the same frame.
    {
        std::map<std::pair<bool, int>, std::vector<std::string>> byTarget;
        const auto noteMatched = [&](bool morph, const auto& frames,
                                     const mdl::NameIndex& index, auto nameOf) {
            std::set<std::string> seen;
            for (const auto& frame : frames) {
                const std::string name = nameOf(frame);
                if (!seen.insert(name).second)
                    continue;
                const int target = mdl::FindInNameIndex(index, name.c_str());
                if (target >= 0)
                    byTarget[{morph, target}].push_back(name);
            }
        };
        noteMatched(false, motion.bones, boneIndex,
                    [&](const vmd::BoneFrame& frame) {
                        char name[30] = {};
                        header.CopyBoneName(name, frame.name);
                        return std::string(name);
                    });
        noteMatched(true, motion.morphs, morphIndex,
                    [](const vmd::MorphFrame& frame) {
                        char name[30] = {};
                        vmd::Header::CopyName(name, frame.name);
                        return std::string(name);
                    });
        for (const auto& [source, target] : map.bones)
            byTarget[{false, target}].push_back(source);
        for (const auto& [source, target] : map.morphs)
            byTarget[{true, target}].push_back(source);
        std::wstring warning;
        for (const auto& [key, sources] : byTarget) {
            if (sources.size() < 2)
                continue;
            const auto& names = key.first ? morphNames : boneNames;
            warning += key.first ? L"［モーフ］" : L"［ボーン］";
            warning += SjisWide(names[static_cast<std::size_t>(key.second)]);
            warning += L" ← ";
            for (std::size_t i = 0; i < sources.size(); ++i) {
                if (i)
                    warning += L", ";
                warning += SjisWide(sources[i]);
            }
            warning += L"\n";
        }
        if (!warning.empty()) {
            const bool english = app.EnglishUI() != 0;
            const std::wstring message =
                (english ? L"Several source tracks are assigned to the same "
                           L"target. Later keys overwrite earlier ones on "
                           L"the same frame.\n\n"
                         : L"複数のソーストラックが同じ割り当て先に設定されています。"
                           L"同じフレームでは後のキーが上書きします。\n\n") +
                warning +
                (english ? L"\nLoad anyway?" : L"\nこのまま読み込みますか？");
            if (MessageBoxW(app.MainWindow(), message.c_str(),
                            english ? L"Load motion (retarget)"
                                    : L"モーション読込（リターゲット）",
                            MB_OKCANCEL | MB_ICONWARNING) != IDOK)
                return false;
        }
    }
    motion.Apply(app, *model, header, &map);
    return true;
}

bool ReadMotion(MMDApp& app, const wchar_t* path) {
    MotionReader file(path);
    if (!file.IsOpen()) {
        files::ReportFileError(app.MainWindow(), app.EnglishUI(), files::Operation::Open, errno);
        return false;
    }

    vmd::Header header;
    if (!file.Read(header.text))
        return false;
    const bool legacy = header.Legacy();
    if (!legacy && !header.Current()) {
        MessageBoxA(app.MainWindow(),
                    app.EnglishUI() ? "This is not Vocaloid Motion Data file !!" : kJpNotVmd,
                    app.EnglishUI() ? "load motion file" : kJpTitleMotionLoad, MB_OK);
        return false;
    }

    const auto length = legacy ? vmd::kLegacyTargetNameLength : vmd::kTargetNameLength;
    if (!file.ReadBytes(header.text, length) || !ConfirmTarget(app, header.text, legacy))
        return false;
    if (!app.CameraMode()) {
        ModelMotion motion;
        if (!motion.Read(file))
            return false;
        motion.Apply(app, *app.SelectedModel(), header);
        return true;
    }

    if (!file.SkipTrack<vmd::BoneFrame>() || !file.SkipTrack<vmd::MorphFrame>())
        return false;
    if (file.AtEnd()) {
        MessageBoxA(app.MainWindow(),
                    app.EnglishUI() ? "This motion data has not camera/light data !!" : kJpNoCamLight,
                    app.EnglishUI() ? "load motion data" : kJpTitleMotionLoad, MB_OK);
        return false;
    }
    return legacy ? LoadSceneTracks<vmd::CameraFrameV1>(app, file)
                  : LoadSceneTracks<vmd::CameraFrame>(app, file);
}
} // namespace

int LoadVmdMotion(MMDApp& app, const wchar_t* path) try {
    if (!path || !*path || !ReadMotion(app, path))
        return 0;

    // Release the input and temporary records before refreshing the editor.
    PanelPaint(&app);
    SelectionReeval(&app);
    if (!app.CameraMode())
        return SeekModelFrame(*app.SelectedModel(), app.CurrentFrame(), app.PlaybackPhysicsMode());

    ReloadModels(&app);
    RefreshLightPanel(&app);
    RefreshSelfShadowPanel(&app);
    ApplyGravityTrack(&app);
    return 0;
} catch (const std::bad_alloc&) {
    return 0;
}

int LoadVmdMotionRetarget(MMDApp& app, const wchar_t* path) try {
    if (!path || !*path || !ReadMotionRetarget(app, path))
        return 0;
    PanelPaint(&app);
    SelectionReeval(&app);
    return SeekModelFrame(*app.SelectedModel(), app.CurrentFrame(),
                          app.PlaybackPhysicsMode());
} catch (const std::bad_alloc&) {
    return 0;
}

} // namespace mikudancestudio
