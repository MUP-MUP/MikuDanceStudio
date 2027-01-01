// Shortcut customisation dialog (オプション > ショートカット設定) and
// the runtime dispatch for user-assigned keys.  See shortcut_dialog.hpp
// for the persistence format and the suppression contract with the
// hard-coded keyboard ladder (src/app/key_ladder.cpp).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include "settings_path.hpp"
#include <commctrl.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "mikudancestudio/menu_commands.h"
#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "shortcut_dialog.hpp"

namespace mikudancestudio {
namespace {

constexpr int kModCtrl = 1;
constexpr int kModShift = 2;
constexpr int kModAlt = 4;

struct Binding {
    int vk = 0; // 0 = unassigned
    int mods = 0;
    bool operator==(const Binding& other) const { return vk == other.vk && mods == other.mods; }
    bool operator!=(const Binding& other) const { return !(*this == other); }
};

// Built-in defaults, mirrored from the keyboard ladder.  Commands not
// listed here start unassigned.
const std::map<int, Binding>& DefaultBindings() {
    static const std::map<int, Binding> defaults = {
        {MDS_CMD_SAVE_PROJECT, {'S', kModCtrl}},
        {MDS_CMD_PASTE_AT_DIFFERENT_FRAME, {'F', 0}},
        {MDS_CMD_REGISTER_ALL_MORPH_FRAMES, {'H', 0}},
        {MDS_CMD_INSERT_BONE_CAMERA_FRAME_LINE, {'I', 0}},
        {MDS_CMD_DELETE_BONE_CAMERA_FRAME_LINE, {'K', 0}},
        {MDS_CMD_INSERT_MORPH_LIGHT_FRAME_LINE, {'U', 0}},
        {MDS_CMD_DELETE_MORPH_LIGHT_FRAME_LINE, {'J', 0}},
        {MDS_CMD_MULTIPLY_BONE_FRAMES, {'R', 0}},
        {MDS_CMD_CENTER_POSITION_BIAS, {'D', 0}},
        {MDS_CMD_TOGGLE_BLACK_BACKGROUND, {'B', 0}},
        {MDS_CMD_TOGGLE_MODEL_TRANSPARENCY, {'V', 0}},
        {MDS_CMD_TOGGLE_MODEL_NON_DISPLAY, {'V', kModShift}},
        {panel::kPasteButton, {'V', kModCtrl}},
        {panel::kCopyFramesButton, {'C', kModCtrl}},
        {panel::kPlayButton, {VK_SPACE, 0}},
        {panel::kPreviousFrameButton, {VK_LEFT, 0}},
        {panel::kNextFrameButton, {VK_RIGHT, 0}},
        {panel::kFirstFrameButton, {VK_HOME, 0}},
        {panel::kLastFrameButton, {VK_END, 0}},
        {MDS_CMD_SAVE_PROJECT_AS, {'S', kModCtrl | kModShift}},
        {MDS_CMD_INCREMENT_AND_SAVE, {'S', kModCtrl | kModShift | kModAlt}},
        {MDS_CMD_RESET_POSITION_ROTATION, {VK_OEM_5, 0}},
        {panel::kSelectAllBonesButton, {'A', 0}},
        {panel::kSelectUnregisteredBonesButton, {'S', 0}},
        {panel::kRegisterFrameButton, {VK_RETURN, 0}},
        {panel::kUndoButton, {'Z', kModCtrl}},
        {panel::kRedoButton, {'X', kModCtrl}},
        {panel::kDeleteFramesButton, {VK_DELETE, 0}},
    };
    return defaults;
}

Binding DefaultBinding(int commandId) {
    const auto found = DefaultBindings().find(commandId);
    return found == DefaultBindings().end() ? Binding{} : found->second;
}

// User deviations from the defaults (loaded lazily, saved on edit).
std::map<int, Binding> g_overrides;
bool g_loaded = false;
std::map<int, bool> g_wasDown; // edge detection for dispatch polling

std::wstring ShortcutsPath(MMDApp& app) {
    return SettingsFilePath(app.ExeDir(), L"shortcuts.txt");
}

void EnsureLoaded(MMDApp& app) {
    if (g_loaded)
        return;
    g_loaded = true;
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, ShortcutsPath(app).c_str(), L"rt") != 0 || !stream)
        return;
    char line[128];
    while (fgets(line, static_cast<int>(_countof(line)), stream)) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r')
            continue;
        int id = 0, vk = 0, mods = 0;
        if (sscanf_s(line, "%d %d %d", &id, &vk, &mods) == 3 && id > 0 && vk >= 0 && vk <= 255)
            g_overrides[id] = Binding{vk, mods & (kModCtrl | kModShift | kModAlt)};
    }
    fclose(stream);
}

void SaveOverrides(MMDApp& app) {
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, ShortcutsPath(app).c_str(), L"wt") != 0 || !stream)
        return;
    fprintf(stream, "# MikuDanceStudio shortcuts: <commandId> <virtualKey> <modifiers>\n");
    fprintf(stream, "# modifiers bitmask 1=Ctrl 2=Shift 4=Alt, virtualKey 0 = cleared.\n");
    fprintf(stream, "# Only deviations from the built-in defaults are stored.\n");
    for (const auto& entry : g_overrides)
        fprintf(stream, "%d %d %d\n", entry.first, entry.second.vk, entry.second.mods);
    fclose(stream);
}

Binding CurrentBinding(int commandId) {
    const auto found = g_overrides.find(commandId);
    return found == g_overrides.end() ? DefaultBinding(commandId) : found->second;
}

// Store a binding; storing the default again drops the override.
void SetBinding(MMDApp& app, int commandId, Binding binding) {
    if (binding == DefaultBinding(commandId))
        g_overrides.erase(commandId);
    else
        g_overrides[commandId] = binding;
    SaveOverrides(app);
}

std::wstring KeyName(int vk) {
    switch (vk) {
    case VK_RETURN: return L"Enter";
    case VK_DELETE: return L"Delete";
    case VK_BACK: return L"Backspace";
    case VK_SPACE: return L"Space";
    case VK_TAB: return L"Tab";
    case VK_ESCAPE: return L"Esc";
    case VK_LEFT: return L"Left";
    case VK_RIGHT: return L"Right";
    case VK_UP: return L"Up";
    case VK_DOWN: return L"Down";
    case VK_HOME: return L"Home";
    case VK_END: return L"End";
    case VK_PRIOR: return L"PageUp";
    case VK_NEXT: return L"PageDown";
    case VK_INSERT: return L"Insert";
    case VK_OEM_5: return L"\uFFE5";
    default: break;
    }
    if (vk >= VK_F1 && vk <= VK_F24)
        return L"F" + std::to_wstring(vk - VK_F1 + 1);
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9)
        return L"Num" + std::to_wstring(vk - VK_NUMPAD0);
    const UINT scan = MapVirtualKeyW(static_cast<UINT>(vk), MAPVK_VK_TO_VSC);
    wchar_t name[64] = {};
    if (scan != 0 &&
        GetKeyNameTextW(static_cast<LONG>(scan << 16), name, static_cast<int>(_countof(name))) > 0)
        return name;
    return L"VK" + std::to_wstring(vk);
}

std::wstring BindingText(const Binding& binding) {
    if (binding.vk == 0)
        return L"";
    std::wstring text;
    if (binding.mods & kModCtrl)
        text += L"Ctrl+";
    if (binding.mods & kModShift)
        text += L"Shift+";
    if (binding.mods & kModAlt)
        text += L"Alt+";
    text += KeyName(binding.vk);
    return text;
}

bool KeyDown(int vk) {
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

bool BindingDown(const Binding& binding) {
    if (binding.vk == 0 || !KeyDown(binding.vk))
        return false;
    // Exact modifier match so e.g. plain F and Ctrl+F stay distinct.
    return KeyDown(VK_CONTROL) == ((binding.mods & kModCtrl) != 0) &&
           KeyDown(VK_SHIFT) == ((binding.mods & kModShift) != 0) &&
           KeyDown(VK_MENU) == ((binding.mods & kModAlt) != 0);
}

// Prime edge detection so a key still held from the dialog (or from
// before an assignment) does not fire immediately.
void PrimeDispatchState() {
    g_wasDown.clear();
    for (const auto& entry : g_overrides)
        g_wasDown[entry.first] = BindingDown(entry.second);
}

// ---- command list shown in the dialog ----

struct Row {
    int commandId = -1; // -1 = fixed, non-assignable
    std::wstring label;
    Binding fixedBinding; // for fixed rows
    std::wstring fixedText;
};

std::wstring CleanMenuLabel(const std::wstring& raw, std::wstring* tabSuffix) {
    std::wstring label = raw;
    const std::size_t tab = label.find(L'\t');
    if (tab != std::wstring::npos) {
        if (tabSuffix)
            *tabSuffix = label.substr(tab + 1);
        label.erase(tab);
    }
    label.erase(std::remove(label.begin(), label.end(), L'&'), label.end());
    return label;
}

bool IsDynamicMenuId(int id) {
    // Recent files/scripts and this dialog itself are not assignable.
    return (id >= MDS_CMD_RECENT_PROJECT_FIRST && id <= MDS_CMD_RECENT_PROJECT_LAST) ||
           (id >= MDS_CMD_RECENT_SCRIPT_FIRST && id <= MDS_CMD_RECENT_SCRIPT_LAST) ||
           (id >= MDS_CMD_RECENT_MODEL_FIRST && id <= MDS_CMD_RECENT_MODEL_LAST) ||
           (id >= MDS_CMD_RECENT_MOTION_FIRST && id <= MDS_CMD_RECENT_MOTION_LAST) ||
           id == MDS_CMD_SHORTCUT_SETTINGS;
}

void HarvestMenu(HMENU menu, const std::wstring& path, std::vector<Row>& rows,
                 std::map<int, bool>& seen) {
    const int count = GetMenuItemCount(menu);
    for (int i = 0; i < count; ++i) {
        MENUITEMINFOW info{};
        info.cbSize = sizeof(info);
        info.fMask = MIIM_ID | MIIM_SUBMENU | MIIM_FTYPE;
        if (!GetMenuItemInfoW(menu, static_cast<UINT>(i), TRUE, &info))
            continue;
        wchar_t text[256] = {};
        GetMenuStringW(menu, static_cast<UINT>(i), text, static_cast<int>(_countof(text)),
                       MF_BYPOSITION);
        std::wstring tabSuffix;
        const std::wstring label = CleanMenuLabel(text, &tabSuffix);
        if (info.hSubMenu) {
            HarvestMenu(info.hSubMenu, path.empty() ? label : path + L" > " + label, rows, seen);
        } else if (info.wID != 0 && !(info.fType & MFT_SEPARATOR) && !label.empty() &&
                   !IsDynamicMenuId(static_cast<int>(info.wID)) && !seen[info.wID]) {
            seen[info.wID] = true;
            Row row;
            row.commandId = static_cast<int>(info.wID);
            row.label = path.empty() ? label : path + L" > " + label;
            // A tab suffix in the original label names a default we do
            // not model; keep it visible (assignment still works, but
            // the original key cannot be suppressed).
            if (!tabSuffix.empty() && DefaultBinding(row.commandId).vk == 0)
                row.fixedText = tabSuffix;
            rows.push_back(row);
        }
    }
}

BOOL CALLBACK HarvestButton(HWND child, LPARAM param) {
    auto* context = reinterpret_cast<std::pair<std::vector<Row>*, std::map<int, bool>*>*>(param);
    wchar_t className[64] = {};
    GetClassNameW(child, className, static_cast<int>(_countof(className)));
    if (_wcsicmp(className, L"BUTTON") != 0)
        return TRUE;
    const int id = GetDlgCtrlID(child);
    if (id <= 0 || (*context->second)[id])
        return TRUE;
    wchar_t text[256] = {};
    GetWindowTextW(child, text, static_cast<int>(_countof(text)));
    const std::wstring label = CleanMenuLabel(text, nullptr);
    if (label.empty())
        return TRUE;
    (*context->second)[id] = true;
    Row row;
    row.commandId = id;
    const wchar_t* friendly = nullptr;
    switch (id) {
    case panel::kPreviousFrameButton: friendly = L"1フレーム前"; break;
    case panel::kNextFrameButton: friendly = L"1フレーム次"; break;
    case panel::kFirstFrameButton: friendly = L"最初のフレーム（0フレーム）"; break;
    case panel::kLastFrameButton: friendly = L"最後のキーがあるフレーム"; break;
    case panel::kCopyFramesButton: friendly = L"選択しているキーフレームをコピー"; break;
    case panel::kPasteButton: friendly = L"キーフレームをペースト"; break;
    case panel::kPlayButton: friendly = L"再生／停止"; break;
    default: break;
    }
    row.label = std::wstring(L"ボタン > ") + (friendly ? std::wstring(friendly) : label);
    context->first->push_back(row);
    return TRUE;
}

std::vector<Row> BuildRows(MMDApp& app) {
    std::vector<Row> rows;
    std::map<int, bool> seen;
    if (HMENU menu = GetMenu(app.MainWindow()))
        HarvestMenu(menu, L"", rows, seen);
    std::pair<std::vector<Row>*, std::map<int, bool>*> context{&rows, &seen};
    EnumChildWindows(app.MainWindow(), HarvestButton, reinterpret_cast<LPARAM>(&context));
    // Hard-coded keys with no command ID (or sharing a key with an
    // assignable command) stay fixed; list them so conflicts against
    // them can be warned about.
    const struct {
        const wchar_t* label;
        Binding binding;
    } fixed[] = {
        {L"固定 > ボーン移動ツール", {'Z', 0}},
        {L"固定 > ボーン回転ツール", {'X', 0}},
        {L"固定 > ボーン選択ツール", {'C', 0}},
        {L"固定 > モデル切り替え", {VK_TAB, 0}},
        {L"固定 > モデル切り替え（逆順）", {VK_TAB, kModShift}},
        {L"固定 > 前後のキーへ移動（↑/↓）", {VK_UP, 0}},
        {L"固定 > テンキー視点プリセット", {VK_NUMPAD0, 0}},
        {L"固定 > 自動補間切り替え", {VK_OEM_6, 0}},
        {L"固定 > 座標系切り替え", {'L', 0}},
        {L"固定 > フレーム指定移動", {'G', 0}},
        {L"固定 > 全画面切り替え", {VK_RETURN, kModAlt}},
        {L"固定 > 再生停止／全画面解除", {VK_ESCAPE, 0}},
    };
    for (const auto& entry : fixed) {
        Row row;
        row.label = entry.label;
        row.fixedBinding = entry.binding;
        rows.push_back(row);
    }
    return rows;
}

// ---- dialog ----

constexpr int kListId = 1001;
constexpr int kClearId = 1002;
constexpr int kResetOneId = 1003;
constexpr int kResetAllId = 1004;
constexpr int kCloseId = 1005;

struct DialogState {
    MMDApp* app = nullptr;
    HWND list = nullptr;
    HWND status = nullptr;
    std::vector<Row> rows;
};

std::wstring RowBindingText(const Row& row) {
    if (row.commandId < 0)
        return BindingText(row.fixedBinding) + L"（固定）";
    const Binding binding = CurrentBinding(row.commandId);
    if (binding.vk != 0)
        return BindingText(binding);
    return row.fixedText; // unmodelled original default, if any
}

void RefreshRow(DialogState& state, int index) {
    const std::wstring text = RowBindingText(state.rows[static_cast<std::size_t>(index)]);
    LVITEMW item{};
    item.iSubItem = 1;
    item.pszText = const_cast<wchar_t*>(text.c_str());
    SendMessageW(state.list, LVM_SETITEMTEXTW, static_cast<WPARAM>(index),
                 reinterpret_cast<LPARAM>(&item));
}

void RefreshAllRows(DialogState& state) {
    for (int i = 0; i < static_cast<int>(state.rows.size()); ++i)
        RefreshRow(state, i);
}

int SelectedRow(DialogState& state) {
    return ListView_GetNextItem(state.list, -1, LVNI_SELECTED);
}

void SetStatus(DialogState& state, const std::wstring& text) {
    SetWindowTextW(state.status, text.c_str());
}

bool IsModifierKey(int vk) {
    return vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || vk == VK_LSHIFT ||
           vk == VK_RSHIFT || vk == VK_LCONTROL || vk == VK_RCONTROL || vk == VK_LMENU ||
           vk == VK_RMENU || vk == VK_LWIN || vk == VK_RWIN;
}

bool IsNavigationKey(int vk) {
    return vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT || vk == VK_PRIOR ||
           vk == VK_NEXT || vk == VK_HOME || vk == VK_END || vk == VK_TAB;
}

// Assign `binding` to row `index`, warning about conflicts.  A
// confirmed conflict with another assignable command clears that
// command; a conflict with a fixed key can only be accepted as-is
// (both will fire).
void AssignBinding(DialogState& state, int index, Binding binding) {
    MMDApp& app = *state.app;
    const Row& row = state.rows[static_cast<std::size_t>(index)];
    for (int i = 0; i < static_cast<int>(state.rows.size()); ++i) {
        if (i == index)
            continue;
        const Row& other = state.rows[static_cast<std::size_t>(i)];
        const Binding otherBinding =
            other.commandId < 0 ? other.fixedBinding : CurrentBinding(other.commandId);
        if (otherBinding != binding || binding.vk == 0)
            continue;
        const bool fixed = other.commandId < 0;
        const std::wstring message =
            BindingText(binding) + L" は「" + other.label + L"」に割り当てられています。" +
            (fixed ? L"\n固定キーのため解除できません。両方とも動作しますが、割り当てますか？"
                   : L"\nそちらの割り当てを解除して、こちらに割り当てますか？");
        if (MessageBoxW(GetParent(state.list), message.c_str(), L"ショートカットの競合",
                        MB_YESNO | MB_ICONWARNING) != IDYES) {
            SetStatus(state, L"割り当てをキャンセルしました。");
            return;
        }
        if (!fixed) {
            SetBinding(app, other.commandId, Binding{});
            RefreshRow(state, i);
        }
        break;
    }
    SetBinding(app, row.commandId, binding);
    RefreshRow(state, index);
    PrimeDispatchState();
    SetStatus(state, row.label + L" に " + BindingText(binding) + L" を割り当てました。");
}

void HandleCaptureKey(DialogState& state, int vk) {
    if (IsModifierKey(vk))
        return;
    const int index = SelectedRow(state);
    if (index < 0)
        return;
    const Row& row = state.rows[static_cast<std::size_t>(index)];
    if (row.commandId < 0) {
        SetStatus(state, L"固定キーは変更できません。");
        return;
    }
    Binding binding;
    binding.vk = vk;
    if (KeyDown(VK_CONTROL))
        binding.mods |= kModCtrl;
    if (KeyDown(VK_SHIFT))
        binding.mods |= kModShift;
    if (KeyDown(VK_MENU))
        binding.mods |= kModAlt;
    AssignBinding(state, index, binding);
}

WNDPROC g_listProc = nullptr;

LRESULT CALLBACK ListProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    // State lives on the dialog; the list view's own GWLP_USERDATA is
    // left to the common control.
    auto* state = reinterpret_cast<DialogState*>(GetWindowLongPtrW(GetParent(hwnd), GWLP_USERDATA));
    if (state && (message == WM_KEYDOWN || message == WM_SYSKEYDOWN)) {
        const int vk = static_cast<int>(wParam);
        // Plain navigation keys still move the selection; with Ctrl or
        // Alt they are assignable like any other key.
        const bool navigation = IsNavigationKey(vk) && !KeyDown(VK_CONTROL) && !KeyDown(VK_MENU);
        if (!navigation && !IsModifierKey(vk)) {
            HandleCaptureKey(*state, vk);
            return 0;
        }
    }
    if (message == WM_CHAR || message == WM_SYSCHAR)
        return 0; // keep letter keys from jumping the selection
    return CallWindowProcW(g_listProc, hwnd, message, wParam, lParam);
}

LRESULT CALLBACK DialogProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (message == WM_CREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        state = static_cast<DialogState*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
        const HINSTANCE instance = create->hInstance;
        const HFONT font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        const auto make = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y,
                              int w, int h, int id, DWORD exStyle = 0) {
            HWND child = CreateWindowExW(exStyle, cls, text, WS_CHILD | WS_VISIBLE | style, x, y,
                                         w, h, hwnd,
                                         reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                         instance, nullptr);
            if (child)
                SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
            return child;
        };
        make(L"STATIC",
             L"行を選択してキーを押すと割り当てます（Ctrl / Shift / Alt 併用可）。",
             0, 12, 10, 560, 18, -1);
        state->list = make(WC_LISTVIEWW, L"",
                           LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_TABSTOP, 12, 34,
                           560, 430, kListId, WS_EX_CLIENTEDGE);
        ListView_SetExtendedListViewStyle(state->list,
                                          LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH;
        column.pszText = const_cast<wchar_t*>(L"コマンド");
        column.cx = 400;
        SendMessageW(state->list, LVM_INSERTCOLUMNW, 0, reinterpret_cast<LPARAM>(&column));
        column.pszText = const_cast<wchar_t*>(L"ショートカット");
        column.cx = 140;
        SendMessageW(state->list, LVM_INSERTCOLUMNW, 1, reinterpret_cast<LPARAM>(&column));
        for (int i = 0; i < static_cast<int>(state->rows.size()); ++i) {
            LVITEMW item{};
            item.mask = LVIF_TEXT;
            item.iItem = i;
            item.pszText = const_cast<wchar_t*>(state->rows[static_cast<std::size_t>(i)].label.c_str());
            SendMessageW(state->list, LVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&item));
        }
        RefreshAllRows(*state);
        g_listProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
            state->list, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(ListProc)));
        state->status = make(L"STATIC", L"", 0, 12, 470, 560, 18, -1);
        make(L"BUTTON", L"割り当て解除", BS_PUSHBUTTON | WS_TABSTOP, 12, 494, 110, 26, kClearId);
        make(L"BUTTON", L"既定に戻す", BS_PUSHBUTTON | WS_TABSTOP, 130, 494, 110, 26,
             kResetOneId);
        make(L"BUTTON", L"全て既定に戻す", BS_PUSHBUTTON | WS_TABSTOP, 248, 494, 130, 26,
             kResetAllId);
        make(L"BUTTON", L"閉じる", BS_PUSHBUTTON | WS_TABSTOP, 462, 494, 110, 26, kCloseId);
        SetFocus(state->list);
        return 0;
    }
    if (message == WM_COMMAND && state) {
        MMDApp& app = *state->app;
        const int index = SelectedRow(*state);
        switch (LOWORD(wParam)) {
        case kClearId:
            if (index >= 0 && state->rows[static_cast<std::size_t>(index)].commandId < 0)
                SetStatus(*state, L"固定キーは変更できません。");
            else if (index >= 0) {
                SetBinding(app, state->rows[static_cast<std::size_t>(index)].commandId, Binding{});
                RefreshRow(*state, index);
                PrimeDispatchState();
                SetStatus(*state, L"割り当てを解除しました。");
            }
            return 0;
        case kResetOneId:
            if (index >= 0 && state->rows[static_cast<std::size_t>(index)].commandId < 0)
                SetStatus(*state, L"固定キーは変更できません。");
            else if (index >= 0) {
                const int id = state->rows[static_cast<std::size_t>(index)].commandId;
                SetBinding(app, id, DefaultBinding(id));
                RefreshRow(*state, index);
                PrimeDispatchState();
                SetStatus(*state, L"既定のショートカットに戻しました。");
            }
            return 0;
        case kResetAllId:
            if (MessageBoxW(hwnd, L"全てのショートカットを既定に戻しますか？",
                            L"ショートカット設定", MB_YESNO | MB_ICONQUESTION) == IDYES) {
                g_overrides.clear();
                SaveOverrides(app);
                RefreshAllRows(*state);
                PrimeDispatchState();
                SetStatus(*state, L"全て既定に戻しました。");
            }
            return 0;
        case kCloseId:
        case IDCANCEL:
            DestroyWindow(hwnd);
            return 0;
        default:
            break;
        }
    }
    if (message == WM_CLOSE) {
        DestroyWindow(hwnd);
        return 0;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

} // namespace

void ShowShortcutSettingsDialog(MMDApp* app) {
    if (!app)
        return;
    EnsureLoaded(*app);
    static bool registered = false;
    const HINSTANCE instance = static_cast<HINSTANCE>(app->HInstance());
    if (!registered) {
        INITCOMMONCONTROLSEX controls{};
        controls.dwSize = sizeof(controls);
        controls.dwICC = ICC_LISTVIEW_CLASSES;
        InitCommonControlsEx(&controls);
        WNDCLASSW wc{};
        wc.lpfnWndProc = DialogProc;
        wc.hInstance = instance;
        wc.lpszClassName = L"MdsShortcutSettingsDialog";
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(IDC_ARROW));
        if (!RegisterClassW(&wc))
            return;
        registered = true;
    }
    DialogState state;
    state.app = app;
    state.rows = BuildRows(*app);
    HWND parent = app->MainWindow();
    RECT parentRect{};
    GetWindowRect(parent, &parentRect);
    int dialogX = 0, dialogY = 0;
    {
        // Centre on the main window, clamped to its monitor work area.
        dialogX = parentRect.left + ((parentRect.right - parentRect.left) - 596) / 2;
        dialogY = parentRect.top + ((parentRect.bottom - parentRect.top) - 560) / 2;
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoW(MonitorFromRect(&parentRect, MONITOR_DEFAULTTONEAREST), &mi)) {
            dialogX = std::clamp(dialogX, static_cast<int>(mi.rcWork.left),
                                 std::max(static_cast<int>(mi.rcWork.left),
                                          static_cast<int>(mi.rcWork.right) - 596));
            dialogY = std::clamp(dialogY, static_cast<int>(mi.rcWork.top),
                                 std::max(static_cast<int>(mi.rcWork.top),
                                          static_cast<int>(mi.rcWork.bottom) - 560));
        }
    }
    HWND dialog = CreateWindowExW(WS_EX_DLGMODALFRAME, L"MdsShortcutSettingsDialog",
                                  L"ショートカット設定", WS_POPUP | WS_CAPTION | WS_SYSMENU,
                                  dialogX, dialogY, 596, 560, parent,
                                  nullptr, instance, &state);
    if (!dialog)
        return;
    EnableWindow(parent, FALSE);
    ShowWindow(dialog, SW_SHOW);
    MSG msg{};
    while (IsWindow(dialog) && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        // No IsDialogMessage: Enter/Esc/letters are assignable keys
        // here, not dialog navigation.
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    EnableWindow(parent, TRUE);
    SetForegroundWindow(parent);
    PrimeDispatchState();
}

void DispatchCustomShortcuts(MMDApp* app, bool allowsShortcuts) {
    if (!app)
        return;
    EnsureLoaded(*app);
    if (g_overrides.empty())
        return;
    const HWND main = app->MainWindow();
    for (const auto& entry : g_overrides) {
        const bool down = BindingDown(entry.second);
        const bool wasDown = g_wasDown[entry.first];
        g_wasDown[entry.first] = down;
        if (!down || wasDown || !allowsShortcuts || entry.second.vk == 0)
            continue;
        if (entry.first == panel::kPlayButton) {
            // Match the hard-coded P key: keep the toggle's check
            // state in sync with playback.
            CheckDlgButton(main, panel::kPlayButton,
                           app->PlaybackActive() ? BST_UNCHECKED : BST_CHECKED);
        }
        SendMessageA(main, WM_COMMAND, static_cast<WPARAM>(entry.first), 0);
    }
}

bool ShortcutDefaultSuppressed(MMDApp* app, int commandId) {
    if (!app)
        return false;
    EnsureLoaded(*app);
    return g_overrides.find(commandId) != g_overrides.end();
}

} // namespace mikudancestudio
