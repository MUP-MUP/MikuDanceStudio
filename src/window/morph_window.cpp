// Modeless 表情モーフ window: search + morph panel-group filter
// (眉/目/口/その他 = MorphPanel eyebrow/eye/mouth/other; system-panel
// morphs such as the base morph are not listed) and one row per morph
// with name, 0-1 slider, numeric value, key-register button and
// previous/next-key jump buttons. Slider/numeric edits only preview
// (morph value); a key is registered only from the 登録 button, exactly
// like the main morph lanes. Rows are a reused pool sized to the
// visible area, so models with hundreds of morphs stay cheap; a timer
// poll follows model switches and frame/value changes.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "morph_window.hpp"
#include "settings_path.hpp"

#include <Windows.h>
#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <string>
#include <vector>

#include "mikudancestudio/mmd_app.hpp"
#include "mikudancestudio/model.hpp"
#include "mikudancestudio/panel_controls.hpp"
#include "mikudancestudio/ported_funcs.hpp"
#include "mikudancestudio/timeline_selection_grid.hpp"
#include "../model/selected_keys.hpp"

namespace mikudancestudio {
namespace {

constexpr int kHeaderHeight = 66;
constexpr int kRowHeight = 30;
constexpr int kMargin = 8;
constexpr int kRowPadding = 6; // extra left/right inset for morph rows
constexpr int kSearchEditId = 1001;
constexpr int kFirstCheckId = 1010; // + panel - 1
constexpr int kScrollBarId = 1020;
constexpr UINT_PTR kPollTimerId = 1;
constexpr COLORREF kBg = RGB(0x2B, 0x2B, 0x2E);
constexpr COLORREF kSurface = RGB(0x3A, 0x3A, 0x3E);
constexpr COLORREF kText = RGB(0xE8, 0xE8, 0xEA);
constexpr COLORREF kBorder = RGB(0x5A, 0x5A, 0x60);
constexpr COLORREF kAccent = RGB(0x14, 0xB8, 0xA6);
constexpr COLORREF kSeparator = RGB(0x4A, 0x4A, 0x52);

HWND g_window = nullptr;
MMDApp* g_app = nullptr;
HWND g_searchEdit = nullptr;
HWND g_checks[4] = {};
HWND g_countLabel = nullptr;
HWND g_scrollBar = nullptr;
HFONT g_font = nullptr; // borrowed from a main-window control
bool g_groupEnabled[5] = {false, true, true, true, true}; // by MorphPanel
std::wstring g_search;
std::vector<int> g_filtered;
int g_scroll = 0;
bool g_updating = false;
int g_draggingRow = -1;
int g_focusedEditRow = -1;
const mdl::ModelRecord* g_modelPtr = nullptr;
int g_modelSlot = -1;
std::uint32_t g_morphCount = 0;
int g_frame = -1;
RECT g_savedRect{};
bool g_savedRectValid = false;
bool g_docked = true; // default: right black bar
bool g_enabled = true; // default: shown at startup
bool g_dockLoaded = false;
bool g_isChild = false; // current window is the docked child
int g_layoutWidth = -1; // last size Layout() ran for (skip no-op WM_SIZE)
int g_layoutHeight = -1;
bool g_inSizeMove = false; // floating window drag-resize in progress
bool g_layoutPending = false; // layout deferred until WM_EXITSIZEMOVE
int g_scrollBarRange = -1; // last scrollbar state pushed (avoid redraws)
int g_scrollBarPage = -1;
int g_scrollBarPos = -1;

std::wstring MorphDataPath(const wchar_t* name) {
    return SettingsFilePath(g_app->ExeDir(), name);
}

void LoadDockSetting() {
    if (g_dockLoaded || !g_app)
        return;
    g_dockLoaded = true;
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, MorphDataPath(L"morph_window.txt").c_str(), L"rt") == 0 && stream) {
        int value = 1, enabled = 1;
        if (fscanf_s(stream, "%d %d", &value, &enabled) >= 1) {
            g_docked = value != 0;
            g_enabled = enabled != 0;
        }
        fclose(stream);
    }
}

void SaveDockSetting() {
    FILE* stream = nullptr;
    if (_wfopen_s(&stream, MorphDataPath(L"morph_window.txt").c_str(), L"wt") == 0 && stream) {
        fprintf(stream, "%d %d\n", g_docked ? 1 : 0, g_enabled ? 1 : 0);
        fclose(stream);
    }
}

// Right letterbox bar in main-client coordinates. False when the bar is
// too narrow to hold the panel (caller falls back to floating).
bool DockRect(RECT& rect) {
    if (!g_app)
        return false;
    RECT client{};
    GetClientRect(g_app->MainWindow(), &client);
    const RECT& view = g_app->ViewportRect();
    if (client.right - view.right < 260 || view.bottom - view.top < 200)
        return false;
    rect = {view.right, view.top, client.right, view.bottom};
    return true;
}

struct Row {
    HWND name = nullptr;
    HWND slider = nullptr;
    HWND edit = nullptr;
    HWND reg = nullptr;
    HWND prev = nullptr;
    HWND next = nullptr;
    int morph = -1;
    bool selected = false; // its timeline track is the selected one
};
std::vector<Row> g_rows;
std::vector<int> g_separatorRows; // pool rows starting a new morph group

bool English() {
    return g_app && g_app->EnglishUI() != 0;
}

mdl::ModelRecord* CurrentModel() {
    return g_app ? g_app->SelectedModel() : nullptr;
}

std::wstring WideName(const char* text, std::size_t capacity) {
    std::size_t length = 0;
    while (length < capacity && text[length] != '\0')
        ++length;
    if (length == 0)
        return {};
    const int size = MultiByteToWideChar(932, 0, text, static_cast<int>(length), nullptr, 0);
    if (size <= 0)
        return {};
    std::wstring wide(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(932, 0, text, static_cast<int>(length), wide.data(), size);
    return wide;
}

std::wstring MorphName(const mdl::MorphRecord& morph, bool english) {
    const wchar_t* text = english ? morph.enText : morph.jpText;
    if (text && text[0] != L'\0')
        return text;
    std::wstring name = WideName(english ? morph.nameEn : morph.name, sizeof(morph.name));
    if (name.empty())
        name = WideName(morph.name, sizeof(morph.name));
    return name;
}

std::wstring Lower(std::wstring text) {
    for (auto& ch : text)
        ch = static_cast<wchar_t>(std::towlower(ch));
    return text;
}

int VisibleRows() {
    RECT client{};
    GetClientRect(g_window, &client);
    return std::max(1, (static_cast<int>(client.bottom) - kHeaderHeight - kMargin) / kRowHeight);
}

void SetControlText(HWND control, const std::wstring& text) {
    wchar_t current[256] = {};
    GetWindowTextW(control, current, static_cast<int>(_countof(current)));
    if (text != current)
        SetWindowTextW(control, text.c_str());
}

std::wstring FormatValue(float value) {
    wchar_t text[32];
    swprintf_s(text, L"%.3f", static_cast<double>(value));
    return text;
}

void RefreshRows() {
    auto* model = CurrentModel();
    const int visible = VisibleRows();
    std::vector<int> selectedMorphs;
    if (model && model->displayFrames)
        for (int i = 0; i < model->facialFrameCount; ++i)
            if (model->displayFrames[i].selected)
                selectedMorphs.push_back(model->displayFrames[i].targetIndex);
    g_scroll = std::clamp(g_scroll, 0, std::max(0, static_cast<int>(g_filtered.size()) - visible));
    for (int i = 0; i < static_cast<int>(g_rows.size()); ++i) {
        auto& row = g_rows[i];
        const int index = g_scroll + i;
        const bool show = model && model->morphs && i < visible &&
                          index < static_cast<int>(g_filtered.size()) &&
                          g_filtered[index] >= 0 &&
                          static_cast<unsigned>(g_filtered[index]) < model->morphCount;
        const int morph = show ? g_filtered[index] : -1;
        row.morph = morph;
        const bool selected =
            morph >= 0 && std::find(selectedMorphs.begin(), selectedMorphs.end(), morph) !=
                              selectedMorphs.end();
        if (row.selected != selected) {
            row.selected = selected;
            if (row.name)
                InvalidateRect(row.name, nullptr, TRUE);
        }
        for (HWND control : {row.name, row.slider, row.edit, row.reg, row.prev, row.next})
            if (IsWindowVisible(control) != (show ? TRUE : FALSE))
                ShowWindow(control, show ? SW_SHOW : SW_HIDE);
        if (!show)
            continue;
        const auto& record = model->morphs[morph];
        SetControlText(row.name, MorphName(record, English()));
        if (g_draggingRow != i) {
            const int pos = static_cast<int>(
                std::lround(std::clamp(record.value, 0.0f, 1.0f) * 1000.0f));
            if (static_cast<int>(SendMessageW(row.slider, TBM_GETPOS, 0, 0)) != pos)
                SendMessageW(row.slider, TBM_SETPOS, TRUE, pos);
        }
        if (g_focusedEditRow != i) {
            g_updating = true;
            SetControlText(row.edit, FormatValue(record.value));
            g_updating = false;
        }
    }
    // Separator lines sit above pool rows whose morph panel (group)
    // differs from the row above; repaint the background only when
    // that set changes (scroll/filter/model), not on every poll.
    std::vector<int> separators;
    if (model && model->morphs) {
        for (int i = 1; i < visible && g_scroll + i < static_cast<int>(g_filtered.size()); ++i) {
            const int prev = g_filtered[g_scroll + i - 1];
            const int cur = g_filtered[g_scroll + i];
            if (prev >= 0 && cur >= 0 &&
                static_cast<unsigned>(prev) < model->morphCount &&
                static_cast<unsigned>(cur) < model->morphCount &&
                model->morphs[prev].panel != model->morphs[cur].panel)
                separators.push_back(i);
        }
    }
    if (separators != g_separatorRows) {
        g_separatorRows = separators;
        if (g_window)
            InvalidateRect(g_window, nullptr, FALSE);
    }
    if (g_scrollBar) {
        const int range = std::max(0, static_cast<int>(g_filtered.size()) - 1);
        if (range != g_scrollBarRange || visible != g_scrollBarPage ||
            g_scroll != g_scrollBarPos) {
            g_scrollBarRange = range;
            g_scrollBarPage = visible;
            g_scrollBarPos = g_scroll;
            SCROLLINFO info{};
            info.cbSize = sizeof(info);
            info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
            info.nMin = 0;
            info.nMax = range;
            info.nPage = static_cast<UINT>(visible);
            info.nPos = g_scroll;
            SetScrollInfo(g_scrollBar, SB_CTL, &info, TRUE);
        }
    }
}

void RebuildFilter(bool resetScroll) {
    if (resetScroll)
        g_scroll = 0;
    g_filtered.clear();
    auto* model = CurrentModel();
    std::uint32_t total = 0;
    if (model && model->morphs) {
        const std::wstring needle = Lower(g_search);
        for (std::uint32_t i = 0; i < model->morphCount; ++i) {
            const auto& morph = model->morphs[i];
            const int panel = static_cast<int>(morph.panel);
            if (panel < 1 || panel > 4)
                continue;
            ++total;
            if (!g_groupEnabled[panel])
                continue;
            if (!needle.empty() &&
                Lower(MorphName(morph, false)).find(needle) == std::wstring::npos &&
                Lower(MorphName(morph, true)).find(needle) == std::wstring::npos)
                continue;
            g_filtered.push_back(static_cast<int>(i));
        }
    }
    g_modelPtr = model;
    g_modelSlot = g_app ? g_app->SelectedModelSlot() : -1;
    g_morphCount = model ? model->morphCount : 0;
    g_frame = g_app ? g_app->CurrentFrame() : -1;
    if (g_countLabel) {
        wchar_t text[64];
        if (English())
            swprintf_s(text, L"%d / %u shown", static_cast<int>(g_filtered.size()), total);
        else
            swprintf_s(text, L"%d / %u 件", static_cast<int>(g_filtered.size()), total);
        SetControlText(g_countLabel, text);
    }
    if (g_window) {
        std::wstring title = English() ? L"Morphs" : L"表情モーフ";
        if (model) {
            std::wstring name = WideName(English() ? model->nameEn : model->name,
                                         sizeof(model->name));
            if (name.empty())
                name = WideName(model->name, sizeof(model->name));
            if (!name.empty())
                title += L" - " + name;
        } else {
            title += English() ? L" (no model)" : L"（モデルなし）";
        }
        SetControlText(g_window, title);
    }
    RefreshRows();
}

void SetScroll(int scroll) {
    const int visible = VisibleRows();
    const int clamped =
        std::clamp(scroll, 0, std::max(0, static_cast<int>(g_filtered.size()) - visible));
    if (clamped == g_scroll)
        return;
    // Row controls are reused for other morphs after scrolling; do not
    // leave an edit focused on a row that now shows a different morph.
    if (g_focusedEditRow >= 0)
        SetFocus(g_window);
    g_scroll = clamped;
    RefreshRows();
}

void SelectMorphTrack(mdl::ModelRecord& model, int morph, bool exclusive = false,
                      bool scrollIntoView = false) {
    if (!model.displayFrames)
        return;
    bool listed = false;
    for (int i = 0; i < model.facialFrameCount; ++i)
        listed = listed || model.displayFrames[i].targetIndex == morph;
    if (!listed)
        return; // morph has no timeline track; leave selection alone
    if (exclusive) {
        // Same set as clicking the track name in the timeline itself.
        if (model.boneSelection)
            std::fill_n(model.boneSelection, model.boneCount, 0);
        model.displayKeyframesPresent = 0;
    }
    for (int i = 0; i < model.facialFrameCount; ++i)
        model.displayFrames[i].selected = model.displayFrames[i].targetIndex == morph ? 1 : 0;
    if (scrollIntoView && model.displayGroups && model.groupCount > 2) {
        // Expand the morph group, then move the track-list scroll so
        // this morph's row is inside the visible page. Sequence
        // numbers mirror DrawModelTracks: root row 0, then a header
        // per group with child rows under expanded groups (group 1,
        // display, has none; group 2 is the morph list). An entry
        // with sequence s shows at display row s - boneListPos.
        model.displayGroups[2].flags = 1;
        int sequence = 0;
        int target = -1;
        for (int group = 1; group < model.groupCount && target < 0; ++group) {
            ++sequence; // group header
            if (!model.displayGroups[group].flags || group == 1)
                continue;
            if (group == 2) {
                for (int i = 0; i < model.facialFrameCount; ++i) {
                    ++sequence;
                    if (model.displayFrames[i].targetIndex == morph) {
                        target = sequence;
                        break;
                    }
                }
            } else if (model.displayBones) {
                for (std::uint32_t i = 0; i < model.displayBoneCount; ++i)
                    if (model.displayBones[i].groupIndex == group)
                        ++sequence;
            }
        }
        if (target > 0 && g_app) {
            RECT client{};
            GetClientRect(g_app->MainWindow(), &client);
            const int page = std::max(
                1, (static_cast<int>(client.bottom) - 303 - TimelineOriginY()) /
                           kTimelineTrackRowHeight -
                       1);
            if (target <= model.boneListPos)
                model.boneListPos = target - 1;
            else if (target - model.boneListPos > page)
                model.boneListPos = target - page;
            model.boneListPos = std::max(0, model.boneListPos);
        }
    }
    RebuildTimelineTrackPanel(g_app);
    PanelPaint(g_app);
    SelectionReeval(g_app);
    RefreshRows(); // name highlight follows the new selection
}

void ApplyValue(int poolRow, float value) {
    auto* model = CurrentModel();
    if (!model || !model->morphs || poolRow < 0 || poolRow >= static_cast<int>(g_rows.size()))
        return;
    const int morph = g_rows[poolRow].morph;
    if (morph < 0 || static_cast<unsigned>(morph) >= model->morphCount)
        return;
    value = std::clamp(value, 0.0f, 1.0f);
    model->morphs[morph].value = value;
    PostViewRefresh(g_app);
    auto& row = g_rows[poolRow];
    const int pos = static_cast<int>(std::lround(value * 1000.0f));
    if (static_cast<int>(SendMessageW(row.slider, TBM_GETPOS, 0, 0)) != pos)
        SendMessageW(row.slider, TBM_SETPOS, TRUE, pos);
    if (g_focusedEditRow != poolRow) {
        g_updating = true;
        SetControlText(row.edit, FormatValue(value));
        g_updating = false;
    }
}

void RegisterRowKey(int poolRow) {
    auto* model = CurrentModel();
    if (!model || poolRow < 0 || poolRow >= static_cast<int>(g_rows.size()))
        return;
    const int morph = g_rows[poolRow].morph;
    if (morph < 0 || static_cast<unsigned>(morph) >= model->morphCount)
        return;
    g_app->SceneModified() = 1;
    BeginModelKeyUndo(*model, g_app->CurrentFrame(), 0, true, false);
    mdl::ClearModelKeySelection(*model);
    RegisterMorphKeyCurrent(model, morph, g_app->CurrentFrame());
    g_app->LastRegisteredFrame() = std::max(g_app->LastRegisteredFrame(), model->maxFrame);
    SelectMorphTrack(*model, morph);
    RefreshRows();
}

void JumpRowKey(int poolRow, bool next) {
    auto* model = CurrentModel();
    if (!model || !model->morphKeys || poolRow < 0 ||
        poolRow >= static_cast<int>(g_rows.size()))
        return;
    const int morph = g_rows[poolRow].morph;
    if (morph < 0 || static_cast<unsigned>(morph) >= model->morphCount)
        return;
    const auto current = static_cast<std::uint32_t>(std::max(g_app->CurrentFrame(), 0));
    std::uint32_t target = 0;
    bool found = false;
    std::uint32_t index = static_cast<std::uint32_t>(morph);
    for (std::size_t steps = 0; steps < mdl::kMorphKeyCapacity; ++steps) {
        const std::uint32_t frame = model->morphKeys[index].frame;
        if (next && frame > current && (!found || frame < target)) {
            target = frame;
            found = true;
        }
        if (!next && frame < current && (!found || frame > target)) {
            target = frame;
            found = true;
        }
        const std::uint32_t link = model->morphKeys[index].next;
        if (link == 0 || link >= mdl::kMorphKeyCapacity)
            break;
        index = link;
    }
    if (!found)
        return;
    g_app->CurrentFrame() = static_cast<int>(target);
    char text[16];
    sprintf_s(text, "%d", g_app->CurrentFrame());
    SetDlgItemTextA(g_app->MainWindow(), panel::kCurrentFrameEdit, text);
    RefreshAfterFrameApply(g_app);
    PostViewRefresh(g_app);
    SelectMorphTrack(*model, morph);
    g_frame = g_app->CurrentFrame();
    RefreshRows();
}

// Dark button/checkbox painter + mouse-wheel forwarding for every
// control in the window (wheel over a row scrolls the list instead of
// nudging the slider under the cursor).
LRESULT CALLBACK ControlSubclassProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                     UINT_PTR, DWORD_PTR) {
    if (msg == WM_SETCURSOR) {
        const int id = GetDlgCtrlID(hwnd);
        if (id >= 3000 && (id - 3000) % 10 == 0) { // morph name: clickable
            SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(IDC_HAND)));
            return TRUE;
        }
    }
    if (msg == WM_MOUSEWHEEL && g_window) {
        SendMessageW(g_window, WM_MOUSEWHEEL, wParam, lParam);
        return 0;
    }
    if (msg == WM_KEYDOWN && (wParam == VK_RETURN || wParam == VK_ESCAPE)) {
        wchar_t className[32] = {};
        GetClassNameW(hwnd, className, static_cast<int>(_countof(className)));
        if (_wcsicmp(className, L"EDIT") == 0) {
            if (wParam == VK_ESCAPE && hwnd == g_searchEdit)
                SetWindowTextW(hwnd, L"");
            SetFocus(g_window);
            return 0;
        }
    }
    if (msg != WM_PAINT && msg != WM_ERASEBKGND)
        return DefSubclassProc(hwnd, msg, wParam, lParam);
    wchar_t className[32] = {};
    GetClassNameW(hwnd, className, static_cast<int>(_countof(className)));
    if (_wcsicmp(className, L"BUTTON") != 0)
        return DefSubclassProc(hwnd, msg, wParam, lParam);
    if (msg == WM_ERASEBKGND)
        return 1;

    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(hwnd, &paint);
    RECT rect{};
    GetClientRect(hwnd, &rect);
    const LONG style = GetWindowLongW(hwnd, GWL_STYLE);
    const LONG type = style & BS_TYPEMASK;
    const bool enabled = IsWindowEnabled(hwnd) != FALSE;
    const bool pressed = (SendMessageW(hwnd, BM_GETSTATE, 0, 0) & BST_PUSHED) != 0;
    const bool checked = SendMessageW(hwnd, BM_GETCHECK, 0, 0) == BST_CHECKED;
    wchar_t text[128] = {};
    GetWindowTextW(hwnd, text, static_cast<int>(_countof(text)));
    HFONT font = reinterpret_cast<HFONT>(SendMessageW(hwnd, WM_GETFONT, 0, 0));
    HGDIOBJ oldFont = font ? SelectObject(dc, font) : nullptr;
    SetBkMode(dc, TRANSPARENT);
    const auto fill = [&](const RECT& area, COLORREF color) {
        HBRUSH brush = CreateSolidBrush(color);
        FillRect(dc, &area, brush);
        DeleteObject(brush);
    };
    const auto frame = [&](const RECT& area, COLORREF color) {
        HPEN pen = CreatePen(PS_SOLID, 1, color);
        HGDIOBJ oldPen = SelectObject(dc, pen);
        HGDIOBJ oldBrush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Rectangle(dc, area.left, area.top, area.right, area.bottom);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(pen);
    };
    if (type == BS_CHECKBOX || type == BS_AUTOCHECKBOX) {
        fill(rect, kBg);
        const int box = 13;
        const int top = rect.top + ((rect.bottom - rect.top) - box) / 2;
        RECT boxRect{rect.left + 1, top, rect.left + 1 + box, top + box};
        fill(boxRect, checked ? kAccent : kSurface);
        frame(boxRect, kBorder);
        if (checked) {
            SetTextColor(dc, RGB(0xFF, 0xFF, 0xFF));
            DrawTextW(dc, L"✓", -1, &boxRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
        SetTextColor(dc, enabled ? kText : RGB(0x77, 0x77, 0x7C));
        RECT textRect{rect.left + box + 5, rect.top, rect.right, rect.bottom};
        DrawTextW(dc, text, -1, &textRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    } else {
        fill(rect, pressed ? kBg : kSurface);
        frame(rect, GetFocus() == hwnd ? kAccent : kBorder);
        SetTextColor(dc, enabled ? kText : RGB(0x77, 0x77, 0x7C));
        RECT textRect = rect;
        if (pressed)
            OffsetRect(&textRect, 1, 1);
        DrawTextW(dc, text, -1, &textRect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    if (oldFont)
        SelectObject(dc, oldFont);
    EndPaint(hwnd, &paint);
    return 0;
}

HWND MakeControl(const wchar_t* className, const wchar_t* text, DWORD style, DWORD exStyle,
                 int id) {
    HWND control = CreateWindowExW(exStyle, className, text, WS_CHILD | WS_VISIBLE | style, 0, 0,
                                   10, 10, g_window,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                   static_cast<HINSTANCE>(g_app->HInstance()), nullptr);
    if (control) {
        if (g_font)
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
        SetWindowSubclass(control, ControlSubclassProc, 0x4D4F, 0);
    }
    return control;
}

void EnsureRows(int count) {
    while (static_cast<int>(g_rows.size()) < count) {
        const int i = static_cast<int>(g_rows.size());
        const int base = 3000 + i * 10;
        Row row;
        row.name = MakeControl(L"STATIC", L"",
                               SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOTIFY, 0, base);
        row.slider = MakeControl(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, 0,
                                 base + 1);
        SendMessageW(row.slider, TBM_SETRANGE, TRUE, MAKELONG(0, 1000));
        SendMessageW(row.slider, TBM_SETPAGESIZE, 0, 100);
        SendMessageW(row.slider, TBM_SETLINESIZE, 0, 10);
        row.edit = MakeControl(L"EDIT", L"0.000", ES_AUTOHSCROLL | WS_TABSTOP, WS_EX_CLIENTEDGE,
                               base + 2);
        row.reg = MakeControl(L"BUTTON", English() ? L"Key" : L"登録",
                              BS_PUSHBUTTON | WS_TABSTOP, 0, base + 3);
        row.prev = MakeControl(L"BUTTON", L"＜", BS_PUSHBUTTON | WS_TABSTOP, 0, base + 4);
        row.next = MakeControl(L"BUTTON", L"＞", BS_PUSHBUTTON | WS_TABSTOP, 0, base + 5);
        g_rows.push_back(row);
    }
}

void Layout() {
    if (!g_window)
        return;
    RECT client{};
    GetClientRect(g_window, &client);
    const int width = static_cast<int>(client.right);
    const int height = static_cast<int>(client.bottom);
    // During a drag-resize of the floating window, moving ~6 controls
    // per row on every WM_SIZE is the flicker source; run once at the
    // end (WM_EXITSIZEMOVE). The docked child never sees size-move
    // messages, so it always lays out immediately (batched below).
    if (g_inSizeMove) {
        g_layoutPending = true;
        return;
    }
    const int visible = VisibleRows();
    EnsureRows(visible);
    const bool sizeChanged = width != g_layoutWidth || height != g_layoutHeight;
    g_layoutWidth = width;
    g_layoutHeight = height;
    // Batch every control move into one DeferWindowPos transaction so
    // the whole panel moves atomically in a single paint, instead of
    // each MoveWindow(..., TRUE) repainting (and erasing) in turn.
    // Controls already at their target rect are skipped entirely.
    HDWP defer = BeginDeferWindowPos(16 + static_cast<int>(g_rows.size()) * 6);
    const auto move = [&](HWND control, int x, int y, int w, int h) {
        if (!control)
            return;
        w = std::max(w, 0);
        h = std::max(h, 0);
        RECT current{};
        GetWindowRect(control, &current);
        POINT origin{current.left, current.top};
        ScreenToClient(g_window, &origin);
        if (origin.x == x && origin.y == y &&
            current.right - current.left == w &&
            current.bottom - current.top == h)
            return;
        if (defer) {
            HDWP next = DeferWindowPos(defer, control, nullptr, x, y, w, h,
                                       SWP_NOZORDER | SWP_NOACTIVATE);
            if (next)
                defer = next;
            else {
                EndDeferWindowPos(defer);
                defer = nullptr;
                MoveWindow(control, x, y, w, h, FALSE);
            }
        } else {
            MoveWindow(control, x, y, w, h, FALSE);
        }
    };
    // Header: search row, then group checkboxes.
    move(GetDlgItem(g_window, 1000), kMargin, 10, 44, 20);
    move(g_searchEdit, kMargin + 46, 8, width - kMargin * 2 - 46, 24);
    static constexpr int kCheckWidths[4] = {52, 52, 52, 76};
    int x = kMargin;
    for (int i = 0; i < 4; ++i) {
        move(g_checks[i], x, 40, kCheckWidths[i], 20);
        x += kCheckWidths[i] + 6;
    }
    move(g_countLabel, x + 4, 40, std::max(0, width - x - 12), 20);
    move(g_scrollBar, width - 18, kHeaderHeight, 18, height - kHeaderHeight);

    const int rowLeft = kMargin + kRowPadding;
    const int right = width - 18 - kMargin - kRowPadding; // left of the scrollbar
    const int nextX = right - 28;
    const int prevX = nextX - 32;
    const int regX = prevX - 48;
    const int editX = regX - 60;
    // Narrow (docked) widths shrink the name column first.
    const int nameWidth = std::clamp(width / 4, 64, 150);
    const int sliderX = rowLeft + nameWidth + 4;
    for (int i = 0; i < static_cast<int>(g_rows.size()); ++i) {
        const int y = kHeaderHeight + i * kRowHeight + 3;
        auto& row = g_rows[i];
        move(row.name, rowLeft, y, nameWidth, 24);
        move(row.slider, sliderX, y, editX - 6 - sliderX, 24);
        move(row.edit, editX, y + 1, 56, 22);
        move(row.reg, regX, y + 1, 44, 22);
        move(row.prev, prevX, y + 1, 28, 22);
        move(row.next, nextX, y + 1, 28, 22);
    }
    if (defer)
        EndDeferWindowPos(defer);
    if (sizeChanged)
        InvalidateRect(g_window, nullptr, FALSE); // separator line lengths
    RefreshRows();
}

// Follow the right letterbox bar. Called from the main window's
// WM_SIZE (so the dock tracks a drag-resize step for step instead of
// jumping every 200 ms poll) and from Poll() as a fallback for
// viewport changes that do not resize the main window.
void SyncDock() {
    if (!g_isChild || !g_window || !g_app)
        return;
    RECT rect{};
    if (!DockRect(rect))
        return;
    RECT current{};
    GetWindowRect(g_window, &current);
    POINT origin{current.left, current.top};
    ScreenToClient(g_app->MainWindow(), &origin);
    if (origin.x == rect.left && origin.y == rect.top &&
        current.right - current.left == rect.right - rect.left &&
        current.bottom - current.top == rect.bottom - rect.top)
        return;
    // No forced redraw: WM_SIZE -> Layout() moves the rows in one
    // batched transaction and invalidates the background once.
    // RedrawWindow(RDW_ALLCHILDREN | RDW_UPDATENOW) here repainted
    // every row control synchronously on each poll tick, which was
    // the resize flicker.
    SetWindowPos(g_window, HWND_TOP, rect.left, rect.top,
                 rect.right - rect.left, rect.bottom - rect.top,
                 SWP_NOACTIVATE);
}

void Poll() {
    SyncDock();
    auto* model = CurrentModel();
    const int slot = g_app ? g_app->SelectedModelSlot() : -1;
    if (model != g_modelPtr || slot != g_modelSlot ||
        (model ? model->morphCount : 0) != g_morphCount) {
        RebuildFilter(true);
        return;
    }
    // Frame moves and external value edits (main morph lanes, playback)
    // show up here; RefreshRows skips the row being dragged/edited.
    g_frame = g_app ? g_app->CurrentFrame() : -1;
    RefreshRows();
}

LRESULT CALLBACK MorphWindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        g_window = hwnd;
        if (HWND ref = GetDlgItem(g_app->MainWindow(), panel::kCopyFramesButton))
            g_font = reinterpret_cast<HFONT>(SendMessageW(ref, WM_GETFONT, 0, 0));
        MakeControl(L"STATIC", English() ? L"Search" : L"検索", SS_LEFT | SS_CENTERIMAGE, 0, 1000);
        g_searchEdit = MakeControl(L"EDIT", g_search.c_str(), ES_AUTOHSCROLL | WS_TABSTOP,
                                   WS_EX_CLIENTEDGE, kSearchEditId);
        SendMessageW(g_searchEdit, EM_SETCUEBANNER, TRUE,
                     reinterpret_cast<LPARAM>(English() ? L"Search morphs" : L"モーフ名で検索"));
        static constexpr const wchar_t* kGroupJp[4] = {L"眉", L"目", L"口", L"その他"};
        static constexpr const wchar_t* kGroupEn[4] = {L"Brow", L"Eye", L"Mouth", L"Other"};
        for (int i = 0; i < 4; ++i) {
            g_checks[i] = MakeControl(L"BUTTON", English() ? kGroupEn[i] : kGroupJp[i],
                                      BS_AUTOCHECKBOX | WS_TABSTOP, 0, kFirstCheckId + i);
            SendMessageW(g_checks[i], BM_SETCHECK,
                         g_groupEnabled[i + 1] ? BST_CHECKED : BST_UNCHECKED, 0);
        }
        g_countLabel = MakeControl(L"STATIC", L"", SS_LEFT | SS_CENTERIMAGE, 0, 1014);
        g_scrollBar = MakeControl(L"SCROLLBAR", L"", SBS_VERT, 0, kScrollBarId);
        SetTimer(hwnd, kPollTimerId, 200, nullptr);
        Layout();
        RebuildFilter(true);
        SetFocus(g_searchEdit);
        return 0;
    }
    case WM_ENTERSIZEMOVE:
        g_inSizeMove = true;
        return 0;
    case WM_EXITSIZEMOVE:
        g_inSizeMove = false;
        if (g_layoutPending) {
            g_layoutPending = false;
            g_layoutWidth = -1; // force the deferred layout
            Layout();
        }
        return 0;
    case WM_SIZE: {
        const int width = LOWORD(lParam);
        const int height = HIWORD(lParam);
        if (!g_inSizeMove && width == g_layoutWidth && height == g_layoutHeight)
            return 0; // no-op resize (e.g. dock repositioned only)
        Layout();
        return 0;
    }
    case WM_TIMER:
        if (wParam == kPollTimerId)
            Poll();
        return 0;
    case WM_COMMAND: {
        const int id = LOWORD(wParam);
        const int notification = HIWORD(wParam);
        if (id == kSearchEditId && notification == EN_CHANGE && !g_updating && g_searchEdit) {
            wchar_t text[256] = {};
            GetWindowTextW(g_searchEdit, text, static_cast<int>(_countof(text)));
            g_search = text;
            RebuildFilter(true);
            return 0;
        }
        if (id >= kFirstCheckId && id < kFirstCheckId + 4 && notification == BN_CLICKED) {
            g_groupEnabled[id - kFirstCheckId + 1] =
                SendMessageW(g_checks[id - kFirstCheckId], BM_GETCHECK, 0, 0) == BST_CHECKED;
            RebuildFilter(true);
            return 0;
        }
        if (id >= 3000) {
            const int poolRow = (id - 3000) / 10;
            const int kind = (id - 3000) % 10;
            if (poolRow < static_cast<int>(g_rows.size())) {
                if (kind == 0 &&
                    (notification == STN_CLICKED || notification == STN_DBLCLK)) {
                    if (auto* model = CurrentModel(); model && g_rows[poolRow].morph >= 0)
                        SelectMorphTrack(*model, g_rows[poolRow].morph, true, true);
                } else if (kind == 2 && notification == EN_SETFOCUS)
                    g_focusedEditRow = poolRow;
                else if (kind == 2 && notification == EN_KILLFOCUS) {
                    if (g_focusedEditRow == poolRow)
                        g_focusedEditRow = -1;
                    RefreshRows(); // reformat the value just typed
                } else if (kind == 2 && notification == EN_CHANGE && !g_updating) {
                    wchar_t text[64] = {};
                    GetWindowTextW(g_rows[poolRow].edit, text,
                                   static_cast<int>(_countof(text)));
                    wchar_t* end = nullptr;
                    const double value = std::wcstod(text, &end);
                    if (end != text)
                        ApplyValue(poolRow, static_cast<float>(value));
                } else if (kind == 3 && notification == BN_CLICKED)
                    RegisterRowKey(poolRow);
                else if (kind == 4 && notification == BN_CLICKED)
                    JumpRowKey(poolRow, false);
                else if (kind == 5 && notification == BN_CLICKED)
                    JumpRowKey(poolRow, true);
            }
            return 0;
        }
        return 0;
    }
    case WM_HSCROLL: {
        const HWND control = reinterpret_cast<HWND>(lParam);
        for (int i = 0; i < static_cast<int>(g_rows.size()); ++i) {
            if (g_rows[i].slider != control)
                continue;
            const int code = LOWORD(wParam);
            if (code == TB_THUMBTRACK || code == TB_THUMBPOSITION)
                g_draggingRow = i;
            const int pos = static_cast<int>(SendMessageW(control, TBM_GETPOS, 0, 0));
            ApplyValue(i, pos / 1000.0f);
            if (code == TB_ENDTRACK) {
                g_draggingRow = -1;
                if (auto* model = CurrentModel(); model && g_rows[i].morph >= 0)
                    SelectMorphTrack(*model, g_rows[i].morph);
                RefreshRows();
            }
            return 0;
        }
        return 0;
    }
    case WM_VSCROLL: {
        const int visible = VisibleRows();
        int scroll = g_scroll;
        switch (LOWORD(wParam)) {
        case SB_LINEUP: scroll -= 1; break;
        case SB_LINEDOWN: scroll += 1; break;
        case SB_PAGEUP: scroll -= visible; break;
        case SB_PAGEDOWN: scroll += visible; break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: {
            SCROLLINFO info{};
            info.cbSize = sizeof(info);
            info.fMask = SIF_TRACKPOS;
            GetScrollInfo(g_scrollBar, SB_CTL, &info);
            scroll = info.nTrackPos;
            break;
        }
        case SB_TOP: scroll = 0; break;
        case SB_BOTTOM: scroll = static_cast<int>(g_filtered.size()); break;
        default: return 0;
        }
        SetScroll(scroll);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        SetScroll(g_scroll - (delta / WHEEL_DELTA) * 3);
        return 0;
    }
    case WM_NOTIFY: {
        auto* header = reinterpret_cast<NMHDR*>(lParam);
        if (header && header->code == NM_CUSTOMDRAW) {
            auto* draw = reinterpret_cast<NMCUSTOMDRAW*>(lParam);
            if (draw->dwDrawStage == CDDS_PREPAINT)
                return CDRF_NOTIFYITEMDRAW;
            if (draw->dwDrawStage == CDDS_ITEMPREPAINT &&
                (draw->dwItemSpec == TBCD_CHANNEL || draw->dwItemSpec == TBCD_THUMB)) {
                HBRUSH brush = CreateSolidBrush(draw->dwItemSpec == TBCD_THUMB ? kAccent : kSurface);
                FillRect(draw->hdc, &draw->rc, brush);
                DeleteObject(brush);
                return CDRF_SKIPDEFAULT;
            }
            if (draw->dwDrawStage == CDDS_ITEMPREPAINT && draw->dwItemSpec == TBCD_TICS)
                return CDRF_SKIPDEFAULT;
        }
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(hwnd, &paint);
        RECT client{};
        GetClientRect(hwnd, &client);
        // Double-buffer: background + separator lines composed off
        // screen, one BitBlt. WS_CLIPCHILDREN keeps row controls out.
        HDC memory = CreateCompatibleDC(dc);
        HBITMAP bitmap = CreateCompatibleBitmap(dc, std::max<LONG>(client.right, 1),
                                                std::max<LONG>(client.bottom, 1));
        if (memory && bitmap) {
            HGDIOBJ oldBitmap = SelectObject(memory, bitmap);
            HBRUSH brush = CreateSolidBrush(kBg);
            FillRect(memory, &client, brush);
            DeleteObject(brush);
            if (!g_separatorRows.empty()) {
                HPEN pen = CreatePen(PS_SOLID, 1, kSeparator);
                HGDIOBJ oldPen = SelectObject(memory, pen);
                const int left = kMargin + kRowPadding;
                const int right = static_cast<int>(client.right) - 18 - kMargin - kRowPadding;
                for (const int row : g_separatorRows) {
                    const int y = kHeaderHeight + row * kRowHeight;
                    MoveToEx(memory, left, y, nullptr);
                    LineTo(memory, right, y);
                }
                SelectObject(memory, oldPen);
                DeleteObject(pen);
            }
            BitBlt(dc, 0, 0, client.right, client.bottom, memory, 0, 0, SRCCOPY);
            SelectObject(memory, oldBitmap);
        }
        if (bitmap)
            DeleteObject(bitmap);
        if (memory)
            DeleteObject(memory);
        EndPaint(hwnd, &paint);
        return 0;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        bool selectedName = false;
        for (const auto& row : g_rows)
            selectedName = selectedName ||
                           (row.name == reinterpret_cast<HWND>(lParam) && row.selected);
        SetTextColor(dc, selectedName ? kAccent : kText);
        SetBkColor(dc, kBg);
        static HBRUSH brush = CreateSolidBrush(kBg);
        return reinterpret_cast<LRESULT>(brush);
    }
    case WM_CTLCOLOREDIT: {
        HDC dc = reinterpret_cast<HDC>(wParam);
        SetTextColor(dc, kText);
        SetBkColor(dc, kSurface);
        static HBRUSH brush = CreateSolidBrush(kSurface);
        return reinterpret_cast<LRESULT>(brush);
    }
    case WM_ERASEBKGND:
        // WM_PAINT fills the whole client (double-buffered); erasing
        // here too only added a visible flash between the two fills.
        return 1;
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        info->ptMinTrackSize = g_isChild ? POINT{240, 200} : POINT{540, 320};
        return 0;
    }
    case WM_CLOSE:
        if (!g_isChild) {
            GetWindowRect(hwnd, &g_savedRect);
            g_savedRectValid = true;
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, kPollTimerId);
        g_window = nullptr;
        g_searchEdit = nullptr;
        g_countLabel = nullptr;
        g_scrollBar = nullptr;
        for (auto& check : g_checks)
            check = nullptr;
        g_rows.clear();
        g_isChild = false;
        g_draggingRow = -1;
        g_focusedEditRow = -1;
        g_layoutWidth = -1;
        g_layoutHeight = -1;
        g_inSizeMove = false;
        g_layoutPending = false;
        g_scrollBarRange = -1;
        g_scrollBarPage = -1;
        g_scrollBarPos = -1;
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

} // namespace

void OpenMorphWindow(MMDApp* app) {
    if (!app)
        return;
    g_app = app;
    LoadDockSetting();
    if (g_window && IsWindow(g_window)) {
        ShowWindow(g_window, SW_SHOW);
        if (!g_isChild)
            SetForegroundWindow(g_window);
        RebuildFilter(false);
        return;
    }
    static bool registered = false;
    const HINSTANCE instance = static_cast<HINSTANCE>(app->HInstance());
    if (!registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = MorphWindowProc;
        wc.hInstance = instance;
        wc.lpszClassName = L"MdsMorphWindow";
        wc.hbrBackground = CreateSolidBrush(kBg);
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(IDC_ARROW));
        if (!RegisterClassW(&wc))
            return;
        registered = true;
    }
    RECT dock{};
    if (g_docked && DockRect(dock)) {
        g_isChild = true;
        HWND window = CreateWindowExW(0, L"MdsMorphWindow", L"",
                                      WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN |
                                          WS_CLIPSIBLINGS | WS_BORDER,
                                      dock.left, dock.top, dock.right - dock.left,
                                      dock.bottom - dock.top, app->MainWindow(), nullptr,
                                      instance, nullptr);
        if (!window) {
            g_isChild = false;
            return;
        }
        ShowWindow(window, SW_SHOW);
        // Above every main-window control, and paint now: the next
        // Present/WM_PAINT no longer covers the dock rectangle, but
        // whatever was drawn there before must not linger.
        SetWindowPos(window, HWND_TOP, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        RedrawWindow(window, nullptr, nullptr,
                     RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        return;
    }
    g_isChild = false;
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT, width = 660, height = 580;
    if (g_savedRectValid) {
        x = g_savedRect.left;
        y = g_savedRect.top;
        width = g_savedRect.right - g_savedRect.left;
        height = g_savedRect.bottom - g_savedRect.top;
    } else {
        RECT main{};
        if (GetWindowRect(app->MainWindow(), &main)) {
            x = main.left + 80;
            y = main.top + 80;
        }
    }
    HWND window = CreateWindowExW(0, L"MdsMorphWindow", English() ? L"Morphs" : L"表情モーフ",
                                  WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, x, y, width, height,
                                  app->MainWindow(), nullptr, instance, nullptr);
    if (!window)
        return;
    ShowWindow(window, SW_SHOW);
    SetForegroundWindow(window);
}

void SyncMorphDock() {
    SyncDock();
}

bool MorphDockedRect(RECT& rect) {
    if (!g_isChild || !g_window || !IsWindow(g_window) || !IsWindowVisible(g_window) ||
        !g_app || !g_app->MainWindow())
        return false;
    RECT windowRect{};
    if (!GetWindowRect(g_window, &windowRect))
        return false;
    POINT origin{windowRect.left, windowRect.top};
    ScreenToClient(g_app->MainWindow(), &origin);
    rect = {origin.x, origin.y, origin.x + (windowRect.right - windowRect.left),
            origin.y + (windowRect.bottom - windowRect.top)};
    return rect.right > rect.left && rect.bottom > rect.top;
}

bool MorphWindowDocked(MMDApp& app) {
    g_app = &app;
    LoadDockSetting();
    return g_docked;
}

bool MorphWindowEnabled(MMDApp& app) {
    g_app = &app;
    LoadDockSetting();
    return g_enabled;
}

void SetMorphWindowEnabled(MMDApp* app, bool enabled) {
    if (!app)
        return;
    g_app = app;
    LoadDockSetting();
    g_enabled = enabled;
    SaveDockSetting();
    if (enabled)
        OpenMorphWindow(app);
    else if (g_window && IsWindow(g_window))
        DestroyWindow(g_window);
}

void SetMorphWindowDocked(MMDApp* app, bool docked) {
    if (!app)
        return;
    g_app = app;
    LoadDockSetting();
    const bool wasOpen = g_window && IsWindow(g_window);
    g_docked = docked;
    SaveDockSetting();
    if (wasOpen) {
        DestroyWindow(g_window);
        OpenMorphWindow(app);
    }
}

} // namespace mikudancestudio
