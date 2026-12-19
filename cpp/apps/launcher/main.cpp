// wincpp-launcher                 waits in the background; Alt+Space shows the search card
// wincpp-launcher --stay [text]   shows the card at once, with `text` typed, and keeps it open: no hotkey is taken
// The card: type to find Start Menu programs, a calculated value, and files by name from the index servers
// (wincpp-search --serve). Enter opens, Ctrl+Enter shows the file in its folder, Esc hides.
// shortcut: no history, no right-click menu, no Run mode and no mods yet (WinRust's rs-launcher has them).
#include <algorithm>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <windows.h>

#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>

#include <wil/com.h>
#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/index.h>
#include <wincpp/pipe.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>
#include <wincpp/ui/style.h>
#include <wincpp/ui/ui.h>

#include "launchcore.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace la = wincpp::launcher;

namespace {

constexpr wchar_t kClass[] = L"WinCppLauncher";
constexpr UINT kResults = WM_APP + 1; // from the worker: wParam is the question's number
constexpr UINT kShow = WM_APP + 2;    // from a second start
constexpr UINT_PTR kTypingTimer = 1;
constexpr int kHotkey = 1;
constexpr UINT kEditId = 100;

struct Found {
    std::vector<la::Item> items;
    std::vector<HICON> icons; // one per item; null for a row without one
    std::size_t total = 0;    // files the servers know of
    bool served = false;      // an index server answered
};

struct State {
    HWND main = nullptr, edit = nullptr;
    bool stay = false;
    wil::unique_hfont input_font;
    wil::unique_hbrush edit_back;
    Found shown;
    std::size_t selected = 0;
    std::optional<std::size_t> hover;
    unsigned asked = 0; // the number of the newest question

    std::mutex lock; // what follows is shared with the worker
    std::condition_variable_any wake;
    std::optional<std::pair<unsigned, std::wstring>> question;
    std::optional<std::pair<unsigned, Found>> answer;
    std::jthread worker;
};
State g;

void free_icons(Found& found) {
    for (const HICON icon : found.icons) {
        if (icon != nullptr) {
            DestroyIcon(icon);
        }
    }
    found.icons.clear();
}

// ---- the worker: everything that waits for a disk or a pipe ----

std::vector<la::Program> start_menu_programs() {
    std::vector<std::wstring> paths;
    for (const KNOWNFOLDERID& id : {FOLDERID_Programs, FOLDERID_CommonPrograms}) { // the user's own first: it wins a name
        wil::unique_cotaskmem_string folder;
        if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &folder))) {
            continue;
        }
        std::error_code ec;
        for (std::filesystem::recursive_directory_iterator it(folder.get(), std::filesystem::directory_options::skip_permission_denied, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->is_regular_file(ec)) {
                paths.push_back(it->path().native());
            }
        }
    }
    return la::programs_from(paths);
}

Found find(const std::wstring& typed, const std::vector<la::Program>& programs) {
    Found out;
    const std::string question = to_utf8(typed);
    const std::vector<std::string> words = index::split_words(question);
    std::vector<std::wstring> files;
    if (!words.empty()) {
        std::vector<std::string> paths;
        const DWORD drives = GetLogicalDrives();
        for (wchar_t drive = L'A'; drive <= L'Z'; ++drive) {
            if ((drives & (1U << (drive - L'A'))) == 0) {
                continue;
            }
            // only a server of the system or an administrator is believed, as in wincpp-search
            const auto reply = pipe::ask(pipe::search_pipe(drive), pipe::Frame{pipe::Kind::search, question}, true);
            if (!reply || !reply.value() || reply.value()->kind != pipe::Kind::reply) {
                continue;
            }
            if (const auto hits = index::from_reply(reply.value()->payload)) {
                out.served = true;
                out.total += hits.value().total;
                paths.insert(paths.end(), hits.value().paths.begin(), hits.value().paths.end());
            }
        }
        index::sort_ranked(paths, words);
        for (std::size_t i = 0; i < paths.size() && i < la::kMaxRows; ++i) {
            files.push_back(to_wide(paths[i]));
        }
    }
    out.items = la::merge(la::calc_item(typed), la::match_programs(programs, words, 4), files);
    for (const la::Item& item : out.items) {
        SHFILEINFOW info = {};
        const bool has = item.kind != la::Kind::calc && SHGetFileInfoW(item.target.c_str(), 0, &info, sizeof(info), SHGFI_ICON | SHGFI_LARGEICON) != 0;
        out.icons.push_back(has ? info.hIcon : nullptr);
    }
    return out;
}

void work(std::stop_token stop) {
    const auto com = wil::CoInitializeEx_failfast(COINIT_APARTMENTTHREADED); // icons of shortcuts come through the shell
    const std::vector<la::Program> programs = start_menu_programs();
    for (;;) {
        std::pair<unsigned, std::wstring> job;
        {
            std::unique_lock guard(g.lock);
            if (!g.wake.wait(guard, stop, [] { return g.question.has_value(); })) {
                return;
            }
            job = std::move(*g.question);
            g.question.reset();
        }
        Found found = find(job.second, programs);
        {
            const std::lock_guard guard(g.lock);
            if (g.answer) {
                free_icons(g.answer->second); // an answer nobody fetched
            }
            g.answer.emplace(job.first, std::move(found));
        }
        PostMessageW(g.main, kResults, job.first, 0);
    }
}

// ---- the card ----

void fit(bool place_on_screen) {
    const int height = px(la::card_height(g.shown.items.size()));
    if (!place_on_screen) {
        SetWindowPos(g.main, nullptr, 0, 0, px(la::kWidth), height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        return;
    }
    POINT at{};
    GetCursorPos(&at);
    MONITORINFO monitor = {sizeof(monitor)};
    GetMonitorInfoW(MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &monitor); // the screen the pointer is on
    const RECT& area = monitor.rcWork;
    SetWindowPos(g.main, HWND_TOPMOST, area.left + (area.right - area.left - px(la::kWidth)) / 2, area.top + (area.bottom - area.top) / 5, px(la::kWidth), height, SWP_NOACTIVATE);
}

void ask_now() {
    const std::wstring typed = text(g.edit);
    {
        const std::lock_guard guard(g.lock);
        g.question.emplace(++g.asked, typed);
    }
    g.wake.notify_one();
}

void take_answer(unsigned number) {
    std::optional<Found> found;
    {
        const std::lock_guard guard(g.lock);
        if (g.answer && g.answer->first == number && number == g.asked) {
            found = std::move(g.answer->second);
            g.answer.reset();
        }
    }
    if (!found) {
        return; // the user typed on: a newer answer is on its way
    }
    free_icons(g.shown);
    g.shown = std::move(*found);
    g.selected = 0;
    g.hover.reset();
    fit(false);
    InvalidateRect(g.main, nullptr, FALSE);
}

void hide() {
    if (g.stay) {
        return;
    }
    ShowWindow(g.main, SW_HIDE);
}

void show_card() {
    SetWindowTextW(g.edit, L"");
    free_icons(g.shown);
    g.shown = {};
    fit(true);
    ShowWindow(g.main, SW_SHOW);
    SetForegroundWindow(g.main);
    SetFocus(g.edit);
}

void open_selected(bool in_folder) {
    if (g.selected >= g.shown.items.size()) {
        return;
    }
    const la::Item item = g.shown.items[g.selected];
    if (item.kind == la::Kind::calc) {
        if (OpenClipboard(g.main)) { // Enter on a sum copies its value
            EmptyClipboard();
            const std::size_t bytes = (item.target.size() + 1) * sizeof(wchar_t);
            if (const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
                if (void* to = GlobalLock(memory)) {
                    std::memcpy(to, item.target.c_str(), bytes);
                    GlobalUnlock(memory);
                    if (SetClipboardData(CF_UNICODETEXT, memory) == nullptr) {
                        GlobalFree(memory);
                    }
                } else {
                    GlobalFree(memory);
                }
            }
            CloseClipboard();
        }
    } else if (in_folder) {
        if (PIDLIST_ABSOLUTE file = ILCreateFromPath(item.target.c_str())) {
            SHOpenFolderAndSelectItems(file, 0, nullptr, 0);
            ILFree(file);
        }
    } else {
        const auto [name, folder] = la::labels(item.target);
        ShellExecuteW(g.main, nullptr, item.target.c_str(), nullptr, folder.empty() ? nullptr : folder.c_str(), SW_SHOWNORMAL);
    }
    hide();
}

std::wstring foot_text() {
    if (text(g.edit).empty()) {
        return std::wstring(t(Text::la_hint));
    }
    if (!g.shown.served) {
        return std::wstring(t(Text::la_no_server));
    }
    return tf<Text::la_found>(g.shown.total);
}

void paint(HDC dc, const RECT& r) {
    const Palette& p = palette();
    const std::wstring face(font_face(current_style()));
    fill(dc, r, p.bg);
    SetBkMode(dc, TRANSPARENT);
    glyph(dc, L"\xE721", RECT{px(16), px(16), px(48), px(48)}, p.dim, 15); // the magnifier
    const auto name_font = make_font(face, 11, FW_SEMIBOLD), small_font = make_font(face, 9);
    const HGDIOBJ before = SelectObject(dc, name_font.get());
    const int radius = is_square(current_style()) ? 0 : px(8);
    for (std::size_t i = 0; i < g.shown.items.size(); ++i) {
        const la::Item& item = g.shown.items[i];
        const int top = px(la::kInputHeight) + static_cast<int>(i) * px(la::kRowHeight);
        const RECT row{px(la::kPad), top, r.right - px(la::kPad), top + px(la::kRowHeight) - px(2)};
        if (i == g.selected || g.hover == i) {
            round_rect(dc, row, radius, i == g.selected ? p.active : p.hover);
        }
        if (i < g.shown.icons.size() && g.shown.icons[i] != nullptr) {
            DrawIconEx(dc, row.left + px(10), top + px(9), g.shown.icons[i], px(32), px(32), 0, nullptr, DI_NORMAL);
        } else if (item.kind == la::Kind::calc) {
            glyph(dc, L"\xE8EF", RECT{row.left + px(10), top + px(9), row.left + px(42), top + px(41)}, p.accent, 16); // a calculator
        }
        SelectObject(dc, name_font.get());
        label(dc, item.title, RECT{row.left + px(54), top + px(6), row.right - px(12), top + px(28)}, p.text, DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
        SelectObject(dc, small_font.get());
        label(dc, item.kind == la::Kind::calc ? std::wstring(t(Text::la_copy)) : item.detail, RECT{row.left + px(54), top + px(27), row.right - px(12), top + px(46)}, p.dim,
            DT_LEFT | DT_PATH_ELLIPSIS | DT_NOPREFIX);
    }
    SelectObject(dc, small_font.get());
    const RECT foot{px(18), r.bottom - px(la::kFootHeight), r.right - px(18), r.bottom};
    fill(dc, RECT{0, foot.top, r.right, foot.top + 1}, p.line);
    label(dc, foot_text(), foot, p.dim, DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(dc, before);
}

/// The keys the input box hands to the card.
LRESULT CALLBACK edit_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_KEYDOWN) {
        if (wp == VK_DOWN || wp == VK_UP) {
            g.selected = la::move_selection(g.selected, wp == VK_DOWN ? 1 : -1, g.shown.items.size());
            InvalidateRect(g.main, nullptr, FALSE);
            return 0;
        }
        if (wp == VK_RETURN) {
            open_selected(GetKeyState(VK_CONTROL) < 0);
            return 0;
        }
        if (wp == VK_ESCAPE) {
            if (g.stay) {
                DestroyWindow(g.main);
            } else {
                hide();
            }
            return 0;
        }
    }
    if (msg == WM_CHAR && (wp == VK_RETURN || wp == VK_ESCAPE || wp == L'\n')) {
        return 0; // no beep for the keys handled above
    }
    return DefSubclassProc(h, msg, wp, lp);
}

LRESULT CALLBACK card_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == settings_message()) {
        g.edit_back.reset();
        InvalidateRect(h, nullptr, TRUE);
        return 0;
    }
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint_buffered(h, [](HDC dc, const RECT& r) { paint(dc, r); });
        return 0;
    case WM_PRINTCLIENT: {
        RECT r{};
        GetClientRect(h, &r);
        paint(reinterpret_cast<HDC>(wp), r);
        return 0;
    }
    case WM_CTLCOLOREDIT: {
        const Palette& p = palette();
        if (!g.edit_back) {
            g.edit_back.reset(CreateSolidBrush(p.bg));
        }
        SetTextColor(reinterpret_cast<HDC>(wp), p.text);
        SetBkColor(reinterpret_cast<HDC>(wp), p.bg);
        return reinterpret_cast<LRESULT>(g.edit_back.get());
    }
    case WM_COMMAND:
        if (LOWORD(wp) == kEditId && HIWORD(wp) == EN_CHANGE) {
            SetTimer(h, kTypingTimer, 90, nullptr); // one question per pause in the typing
        }
        return 0;
    case WM_TIMER:
        if (wp == kTypingTimer) {
            KillTimer(h, kTypingTimer);
            ask_now();
        }
        return 0;
    case kResults:
        take_answer(static_cast<unsigned>(wp));
        return 0;
    case kShow:
        show_card();
        return 0;
    case WM_HOTKEY:
        if (wp == kHotkey) {
            if (IsWindowVisible(h)) {
                hide();
            } else {
                show_card();
            }
        }
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) {
            hide(); // a click anywhere else puts the card away
        } else {
            SetFocus(g.edit);
        }
        return 0;
    case WM_MOUSEMOVE: {
        const auto now = la::row_at(MulDiv(GET_Y_LPARAM(lp), 1000, std::max(px(1000), 1)), g.shown.items.size());
        if (now != g.hover) {
            g.hover = now;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (const auto row = la::row_at(MulDiv(GET_Y_LPARAM(lp), 1000, std::max(px(1000), 1)), g.shown.items.size())) {
            g.selected = *row;
            open_selected(GetKeyState(VK_CONTROL) < 0);
        }
        return 0;
    case WM_DESTROY:
        UnregisterHotKey(h, kHotkey);
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ PWSTR arguments, _In_ int) {
    apply_configured_language();
    std::wstring_view rest = arguments != nullptr ? arguments : L"";
    constexpr std::wstring_view kStay = L"--stay";
    g.stay = rest.starts_with(kStay);
    if (g.stay) {
        rest.remove_prefix(kStay.size());
        while (!rest.empty() && rest.front() == L' ') {
            rest.remove_prefix(1);
        }
    } else if (const HWND other = FindWindowW(kClass, nullptr)) {
        PostMessageW(other, kShow, 0, 0); // one launcher per session: a second start shows the first one's card
        return 0;
    }
    const auto com = wil::CoInitializeEx_failfast(COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX controls = {sizeof(controls), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    WNDCLASSW wc = {};
    wc.lpfnWndProc = card_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClass;
    RegisterClassW(&wc);
    g.main = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kClass, t(Text::la_title).data(), WS_POPUP | WS_CLIPCHILDREN, 0, 0, px(la::kWidth), px(la::card_height(0)), nullptr, nullptr, instance, nullptr);
    if (g.main == nullptr) {
        return 1;
    }
    const COLORREF border = palette().line;
    const DWORD round = DWMWCP_ROUND;
    DwmSetWindowAttribute(g.main, DWMWA_BORDER_COLOR, &border, sizeof(border));
    DwmSetWindowAttribute(g.main, DWMWA_WINDOW_CORNER_PREFERENCE, &round, sizeof(round));

    g.edit = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, px(56), px(16), px(la::kWidth - 76), px(34), g.main, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kEditId)), instance, nullptr);
    g.input_font = make_font(font_face(current_style()), 16);
    SendMessageW(g.edit, WM_SETFONT, reinterpret_cast<WPARAM>(g.input_font.get()), TRUE);
    SendMessageW(g.edit, EM_SETLIMITTEXT, 512, 0);
    SendMessageW(g.edit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(t(Text::la_placeholder).data()));
    SetWindowSubclass(g.edit, edit_proc, 1, 0);

    g.worker = std::jthread(work);
    if (g.stay) {
        show_card();
        SetWindowTextW(g.edit, std::wstring(rest).c_str()); // EN_CHANGE starts the search
        SendMessageW(g.edit, EM_SETSEL, static_cast<WPARAM>(rest.size()), static_cast<LPARAM>(rest.size()));
    } else if (!RegisterHotKey(g.main, kHotkey, MOD_ALT | MOD_NOREPEAT, VK_SPACE)) {
        info(nullptr, t(Text::la_hotkey_taken));
        DestroyWindow(g.main);
    }
    MSG m{};
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    g.worker.request_stop();
    g.wake.notify_all();
    return static_cast<int>(m.wParam);
}
