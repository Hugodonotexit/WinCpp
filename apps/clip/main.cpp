// wincpp-clip: the clipboard history. It stays in the background, keeps the texts and pictures that are copied (in
// memory only, never in a file, and never what a program marks as not to be kept, as password managers do) and
// shows them on Win+V: a click or Enter puts one back on the clipboard and pastes it into the window that was in
// use. `--show` asks the running one for its list.

#include "clipapp.h"

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

#include <windows.h>
#include <windowsx.h>

#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/processes.h>
#include <wincpp/together.h>
#include <wincpp/text.h>
#include <wincpp/ui/look.h>
#include <wincpp/ui/ui.h>

#include "clipcore.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace cl = wincpp::clip;

namespace {

constexpr wchar_t kClass[] = L"WinCppClip";
constexpr UINT kShow = WM_APP + 1;
constexpr UINT_PTR kPaste = 1, kRead = 2;
constexpr int kHotkey = 1;
constexpr int kWidth = 380, kHead = 44, kRow = 60, kPad = 12, kEmpty = 96;
constexpr std::size_t kRows = 6; // in sight at once

enum class Part { none, row, pin, bin, clear };
struct Hot {
    Part part = Part::none;
    std::size_t index = 0;
    bool operator==(const Hot&) const = default;
};

struct {
    HWND main = nullptr;
    HWND target = nullptr;  // the window that was in use when the list opened: the paste goes there
    cl::History history;
    std::size_t selected = 0, scroll = 0;
    Hot hover;
    bool stay = false;      // --stay: for a look; it takes no keyboard, stays open and reads no clipboard
    bool tracking = false;
    int reads_left = 0;     // tries to open a clipboard another program still holds
    UINT excluded = 0, may_keep = 0; // the formats programs mark their copies with
    wil::unique_hfont strong;
} g;

// ---- the clipboard ----

std::optional<cl::Entry> read_clipboard() {
    if (!OpenClipboard(g.main)) {
        return std::nullopt;
    }
    const auto close = wil::scope_exit([] { CloseClipboard(); });
    cl::Entry entry;
    std::uint32_t keep = 1;
    bool has_keep = false;
    if (const HANDLE mark = GetClipboardData(g.may_keep); mark != nullptr && GlobalSize(mark) >= sizeof(keep)) {
        if (const void* bytes = GlobalLock(mark)) {
            std::memcpy(&keep, bytes, sizeof(keep));
            has_keep = true;
            GlobalUnlock(mark);
        }
    }
    if (!cl::may_keep(IsClipboardFormatAvailable(g.excluded) != FALSE, has_keep ? &keep : nullptr)) {
        return entry; // empty: History::add keeps nothing
    }
    if (const HANDLE text = GetClipboardData(CF_UNICODETEXT)) {
        const std::size_t most = GlobalSize(text) / sizeof(wchar_t);
        if (const auto* words = static_cast<const wchar_t*>(GlobalLock(text))) {
            entry.text.assign(words, wcsnlen(words, most));
            GlobalUnlock(text);
        }
    }
    if (!entry.text.empty()) {
        return entry;
    }
    if (const HANDLE picture = GetClipboardData(CF_DIB)) {
        const std::size_t size = GlobalSize(picture);
        if (const auto* bytes = static_cast<const std::uint8_t*>(GlobalLock(picture)); bytes != nullptr && size <= cl::kMostOne) {
            if (const auto shape = cl::read_dib({bytes, size})) {
                entry.image.assign(bytes, bytes + size);
                entry.width = shape->width;
                entry.height = shape->height;
            }
            GlobalUnlock(picture);
        }
    }
    return entry;
}

bool write_clipboard(const cl::Entry& entry) {
    const bool text = !entry.text.empty();
    const std::size_t size = text ? (entry.text.size() + 1) * sizeof(wchar_t) : entry.image.size();
    wil::unique_hglobal memory(GlobalAlloc(GMEM_MOVEABLE, size));
    void* to = memory ? GlobalLock(memory.get()) : nullptr;
    if (to == nullptr) {
        return false;
    }
    std::memcpy(to, text ? static_cast<const void*>(entry.text.c_str()) : static_cast<const void*>(entry.image.data()), size);
    GlobalUnlock(memory.get());
    if (!OpenClipboard(g.main)) {
        return false;
    }
    const auto close = wil::scope_exit([] { CloseClipboard(); });
    EmptyClipboard();
    if (SetClipboardData(text ? CF_UNICODETEXT : CF_DIB, memory.get()) == nullptr) {
        return false;
    }
    (void)memory.release(); // the clipboard owns it now
    return true;
}

// ---- the list ----

std::size_t count() {
    return g.history.entries().size();
}

int height_now() {
    return px(kHead) + (count() == 0 ? px(kEmpty) : static_cast<int>(std::min(count(), kRows)) * px(kRow)) + px(kPad) / 2;
}

RECT row_rect(std::size_t index) {
    const int top = px(kHead) + static_cast<int>(index - g.scroll) * px(kRow);
    return {px(kPad) / 2, top, px(kWidth) - px(kPad) / 2, top + px(kRow)};
}

RECT clear_rect() {
    return {px(kWidth) - px(kPad) - px(120), px(8), px(kWidth) - px(kPad), px(kHead) - px(4)};
}

/// The two small buttons at a row's right end.
RECT pin_rect(const RECT& row) {
    return {row.right - px(72), row.top + px(14), row.right - px(40), row.bottom - px(14)};
}
RECT bin_rect(const RECT& row) {
    return {row.right - px(38), row.top + px(14), row.right - px(6), row.bottom - px(14)};
}

Hot hot_at(int x, int y) {
    const POINT at{x, y};
    const RECT clear = clear_rect();
    if (count() != 0 && PtInRect(&clear, at)) {
        return {Part::clear, 0};
    }
    for (std::size_t i = g.scroll; i < count() && i < g.scroll + kRows; ++i) {
        const RECT row = row_rect(i), pin = pin_rect(row), bin = bin_rect(row);
        if (PtInRect(&row, at)) {
            return {PtInRect(&pin, at) ? Part::pin : PtInRect(&bin, at) ? Part::bin : Part::row, i};
        }
    }
    return {};
}

void keep_in_sight() {
    g.selected = count() == 0 ? 0 : std::min(g.selected, count() - 1);
    const std::size_t most = count() > kRows ? count() - kRows : 0;
    g.scroll = std::min(g.selected < g.scroll ? g.selected : g.selected >= g.scroll + kRows ? g.selected + 1 - kRows : g.scroll, most);
}

/// The window takes the height its rows need and keeps its upper left corner.
void fit() {
    keep_in_sight();
    SetWindowPos(g.main, nullptr, 0, 0, px(kWidth), height_now(), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    round_window(g.main, !is_square(current_style()));
    InvalidateRect(g.main, nullptr, FALSE);
}

void draw(HDC dc, const RECT& all) {
    const Palette& p = palette();
    round_rect(dc, all, 0, p.bg, p.line);
    SetBkMode(dc, TRANSPARENT);
    {
        const auto old = wil::SelectObject(dc, g.strong.get());
        label(dc, t(Text::clip_title), {px(kPad) + px(4), 0, all.right / 2, px(kHead)}, p.text, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }
    const auto font = wil::SelectObject(dc, ui_font());
    if (count() == 0) {
        RECT words{px(kPad) * 2, px(kHead), all.right - px(kPad) * 2, px(kHead) + px(kEmpty)};
        SetTextColor(dc, p.dim);
        DrawTextW(dc, std::wstring(t(Text::clip_empty)).c_str(), -1, &words, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
        return;
    }
    const RECT clear = clear_rect();
    if (g.hover.part == Part::clear) {
        round_rect(dc, clear, px(8), p.hover);
    }
    label(dc, t(Text::clip_clear), clear, p.text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    for (std::size_t i = g.scroll; i < count() && i < g.scroll + kRows; ++i) {
        const cl::Entry& entry = g.history.entries()[i];
        const RECT row = row_rect(i), inner{row.left, row.top + px(2), row.right, row.bottom - px(2)};
        const bool under = g.hover.index == i && g.hover.part != Part::none && g.hover.part != Part::clear;
        if (i == g.selected || under) {
            round_rect(dc, inner, px(8), i == g.selected ? p.active : p.hover);
        }
        if (i == g.selected && is_fluent(current_style())) {
            round_rect(dc, {inner.left, inner.top + px(18), inner.left + px(3), inner.bottom - px(18)}, px(3), p.accent);
        }
        const int right = row.right - px(80);
        if (!entry.image.empty()) {
            const auto shape = cl::read_dib(entry.image);
            const int box = px(kRow) - px(16), x = row.left + px(12), y = row.top + px(8);
            if (shape) {
                const int w = shape->width >= shape->height ? box : std::max(1, box * shape->width / shape->height);
                const int h = shape->height >= shape->width ? box : std::max(1, box * shape->height / shape->width);
                SetStretchBltMode(dc, HALFTONE);
                StretchDIBits(dc, x + (box - w) / 2, y + (box - h) / 2, w, h, 0, 0, shape->width, shape->height, entry.image.data() + shape->bits,
                    reinterpret_cast<const BITMAPINFO*>(entry.image.data()), DIB_RGB_COLORS, SRCCOPY);
            }
            label(dc, tf<Text::clip_picture>(entry.width, entry.height), {x + box + px(12), row.top, right, row.bottom}, p.dim, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        } else {
            RECT words{row.left + px(14), row.top + px(10), right, row.bottom - px(10)};
            SetTextColor(dc, p.text);
            DrawTextW(dc, cl::preview(entry.text, 200).c_str(), -1, &words, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX | DT_END_ELLIPSIS | DT_EDITCONTROL);
        }
        if (under || entry.pinned) {
            const RECT pin = pin_rect(row);
            if (g.hover == Hot{Part::pin, i}) {
                round_rect(dc, pin, px(8), p.line);
            }
            glyph(dc, entry.pinned ? L"\xE841" : L"\xE718", pin, entry.pinned ? p.accent : p.dim, 10);
        }
        if (under) {
            const RECT bin = bin_rect(row);
            if (g.hover == Hot{Part::bin, i}) {
                round_rect(dc, bin, px(8), p.line);
            }
            glyph(dc, L"\xE74D", bin, p.dim, 10);
        }
    }
}

// ---- opening, picking ----

void hide() {
    ShowWindow(g.main, SW_HIDE);
}

/// Near the text cursor of the window in use, or near the pointer; never past the screen's edges.
void place() {
    POINT at{};
    GetCursorPos(&at);
    GUITHREADINFO focus = {sizeof(focus)};
    if (g.target != nullptr && GetGUIThreadInfo(GetWindowThreadProcessId(g.target, nullptr), &focus) && focus.hwndCaret != nullptr) {
        POINT caret{focus.rcCaret.left, focus.rcCaret.bottom};
        if (ClientToScreen(focus.hwndCaret, &caret)) {
            at = {caret.x, caret.y + px(6)};
        }
    }
    MONITORINFO screen = {sizeof(screen)};
    GetMonitorInfoW(MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &screen);
    const RECT& area = screen.rcWork;
    const int width = px(kWidth), height = px(kHead) + static_cast<int>(kRows) * px(kRow) + px(kPad); // room for a full list, so it never grows off the screen
    const int x = std::clamp(static_cast<int>(at.x), static_cast<int>(area.left) + px(8), std::max(static_cast<int>(area.right) - width - px(8), static_cast<int>(area.left)));
    const int y = at.y + height > area.bottom - px(8) ? std::max(static_cast<int>(area.top), static_cast<int>(at.y) - height - px(28)) : at.y;
    SetWindowPos(g.main, HWND_TOPMOST, x, y, width, height_now(), SWP_NOACTIVATE);
}

void show_list() {
    if (IsWindowVisible(g.main)) {
        hide(); // the key that opened it closes it
        return;
    }
    g.target = GetForegroundWindow();
    g.selected = 0;
    g.scroll = 0;
    g.hover = {};
    place();
    fit();
    ShowWindow(g.main, g.stay ? SW_SHOWNOACTIVATE : SW_SHOW);
    if (!g.stay) {
        SetForegroundWindow(g.main);
    }
}

/// Puts the entry on the clipboard and pastes it into the window that was in use.
void pick(std::size_t index) {
    if (index >= count()) {
        return;
    }
    const cl::Entry entry = g.history.entries()[index]; // a copy: writing it moves it to the top of the list
    const HWND target = g.target;
    hide();
    if (!write_clipboard(entry) || target == nullptr || !IsWindow(target)) {
        return;
    }
    SetForegroundWindow(target);
    SetTimer(g.main, kPaste, 80, nullptr); // once the window has the keyboard again
}

void paste_keys() {
    INPUT keys[4] = {};
    const WORD order[4] = {VK_CONTROL, 'V', 'V', VK_CONTROL};
    for (int i = 0; i < 4; ++i) {
        keys[i].type = INPUT_KEYBOARD;
        keys[i].ki.wVk = order[i];
        keys[i].ki.dwFlags = i >= 2 ? KEYEVENTF_KEYUP : 0;
    }
    SendInput(4, keys, sizeof(INPUT));
}

void take_copy() {
    const auto entry = read_clipboard();
    if (!entry) {
        if (--g.reads_left > 0) {
            SetTimer(g.main, kRead, 30, nullptr); // the program that copied still holds the clipboard
        }
        return;
    }
    g.reads_left = 0;
    if (g.history.add(*entry) && IsWindowVisible(g.main)) {
        fit();
    }
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == settings_message()) {
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    switch (msg) {
    case WM_CLIPBOARDUPDATE:
        if (!g.stay) {
            g.reads_left = 5;
            take_copy();
        }
        return 0;
    case WM_HOTKEY:
    case kShow:
        show_list();
        return 0;
    case WM_TIMER:
        KillTimer(h, wp);
        if (wp == kPaste) {
            paste_keys();
        } else if (wp == kRead) {
            take_copy();
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint_buffered(h, draw);
        return 0;
    case WM_MOUSEMOVE: {
        const Hot now = hot_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (now != g.hover) {
            g.hover = now;
            InvalidateRect(h, nullptr, FALSE);
        }
        if (!g.tracking) {
            TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, h, 0};
            g.tracking = TrackMouseEvent(&track) != FALSE;
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g.tracking = false;
        g.hover = {};
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        const Hot at = hot_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        switch (at.part) {
        case Part::row: pick(at.index); break;
        case Part::pin: g.history.toggle_pin(at.index); fit(); break;
        case Part::bin: g.history.remove(at.index); fit(); break;
        case Part::clear: g.history.clear(); fit(); break;
        case Part::none: break;
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        const long long most = count() > kRows ? static_cast<long long>(count() - kRows) : 0;
        g.scroll = static_cast<std::size_t>(std::clamp<long long>(static_cast<long long>(g.scroll) - GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA, 0, most));
        g.selected = std::clamp(g.selected, g.scroll, g.scroll + kRows - 1);
        g.hover = {};
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_KEYDOWN:
        switch (wp) {
        case VK_ESCAPE: hide(); break;
        case VK_RETURN: pick(g.selected); break;
        case VK_UP: g.selected = g.selected > 0 ? g.selected - 1 : 0; fit(); break;
        case VK_DOWN: g.selected = g.selected + 1 < count() ? g.selected + 1 : g.selected; fit(); break;
        case VK_HOME: g.selected = 0; fit(); break;
        case VK_END: g.selected = count() > 0 ? count() - 1 : 0; fit(); break;
        case VK_DELETE: g.history.remove(g.selected); fit(); break;
        case 'P': g.history.toggle_pin(g.selected); fit(); break;
        default: break;
        }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE && !g.stay) {
            hide();
        }
        return 0;
    case WM_CLOSE:
        hide(); // it lives on in the background; ending the program is the task manager's or the installer's
        return 0;
    case WM_DESTROY:
        RemoveClipboardFormatListener(h);
        UnregisterHotKey(h, kHotkey);
        together::leave(); // the loop is shared with the other programs that wait in the background
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace

int wincpp::clip::start(HINSTANCE instance, const wchar_t* arguments) {
    if (const auto code = start_from_task(arguments != nullptr ? arguments : L"", together::kQuiet)) {
        return *code; // the sign-in task: the program starts beside it
    }
    apply_configured_language();
    const std::wstring_view rest = arguments != nullptr ? arguments : L"";
    if (!rest.empty() && rest != L"--show" && rest != L"--stay") {
        info(nullptr, t(Text::clip_usage));
        return 2;
    }
    if (const HWND running = FindWindowW(kClass, nullptr)) {
        if (rest == L"--show") {
            DWORD process = 0;
            GetWindowThreadProcessId(running, &process);
            AllowSetForegroundWindow(process); // its list must be able to take the keyboard
            PostMessageW(running, kShow, 0, 0);
        }
        return 0; // one history
    }
    g.stay = rest == L"--stay";
    WNDCLASSW wc = {};
    wc.lpfnWndProc = proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = app_icon();
    wc.lpszClassName = kClass;
    if (RegisterClassW(&wc) == 0) {
        return 1;
    }
    g.main = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kClass, std::wstring(t(Text::clip_title)).c_str(), WS_POPUP, 0, 0, px(kWidth), px(kHead), nullptr, nullptr, instance, nullptr);
    if (g.main == nullptr) {
        return 1;
    }
    g.strong = make_font(font_face(current_style()), 10, FW_SEMIBOLD);
    g.excluded = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
    g.may_keep = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");
    if (g.stay) {
        // WINCPP_CLIP_TRIAL: a few rows for a look at the list, in place of what the user copied
        if (GetEnvironmentVariableW(L"WINCPP_CLIP_TRIAL", nullptr, 0) != 0) {
            g.history.add({L"https://example.org/a/rather/long/address/that/does/not/fit/on/one/line/of/the/list/and/goes/on/for/a/while?with=a&query=too", {}, 0, 0, false});
            g.history.add({L"A second text\nof two lines", {}, 0, 0, true});
            g.history.add({L"wincpp-clip", {}, 0, 0, false});
        }
        show_list();
    } else {
        AddClipboardFormatListener(g.main);
        // Win+V is Windows' own while Explorer is the shell: then the WinCpp taskbar's key opens the list (--show)
        RegisterHotKey(g.main, kHotkey, MOD_WIN | MOD_NOREPEAT, 'V');
        if (rest == L"--show") {
            show_list();
        }
    }
    return together::loop();
}
