#include "startmenu.h"

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <commctrl.h>
#include <dwmapi.h>
#include <powrprof.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>

#include <wil/resource.h>

#include <wincpp/text.h>
#include <wincpp/ui/look.h>
#include <wincpp/ui/ui.h>

#include "barcore.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace tb = wincpp::taskbar;

namespace wincpp::taskbar::start {

namespace {

constexpr wchar_t kClass[] = L"WinCppStart";
constexpr wchar_t kPinsClass[] = L"WinCppStartPins";
constexpr UINT kFindId = 1, kListId = 2, kSettingsId = 3, kPowerId = 4, kUserId = 5;
constexpr std::size_t kPinColumns = 6, kPinRows = 2;
constexpr int kPinCell = 84, kPinHead = 32; // a cell's height, and the height of the words over and under the grid
constexpr int kWidth = 380, kHeight = 540, kPad = 10, kRow = 34;
constexpr int kWideWidth = 560, kWideHeight = 660, kWidePad = 24; // the Windows 11 look: a wider menu with more air

struct {
    HWND main = nullptr, find = nullptr, list = nullptr, settings = nullptr, power = nullptr;
    bool glass = false;
    std::vector<tb::Program> programs;
    std::vector<int> icons;          // per program: its place in the system's icon list, -1 while not asked for
    std::vector<std::size_t> shown;  // the programs that match what is typed
    bool busy = false;               // a menu or a question of ours is open: losing the focus to it does not close
    HWND pins = nullptr;             // the grid of pinned programs (the Windows 11 look only)
    std::vector<Pinned> pinned;      // what the bar has pinned
    std::vector<wil::unique_hicon> pin_icons;
    std::optional<std::size_t> pin_hover;
    bool pin_tracking = false;
    int pad = 0, row = 0;            // of the open menu, in pixels
    HWND user = nullptr;             // the person's name at the foot (the Windows 11 look only)
    std::optional<std::size_t> pin_focus; // the pinned program the arrow keys stand on
    bool in_list = false;            // the arrow keys have walked down past the grid into the list
} g;

/// The pinned programs shown: what fits the grid.
std::size_t pins_shown() {
    return std::min(g.pinned.size(), kPinColumns * kPinRows);
}

int pins_height() {
    return px(kPinHead) * 2 + static_cast<int>(tb::grid_rows(pins_shown(), kPinColumns, kPinRows)) * px(kPinCell);
}

/// The grid over the list while nothing is typed; the list alone while a program is looked for.
void lay_out_list() {
    RECT r{};
    GetClientRect(g.main, &r);
    const bool grid = g.pins != nullptr && GetWindowTextLengthW(g.find) == 0;
    const int top = g.pad + g.row, bottom = r.bottom - 2 * g.pad - g.row, taken = grid ? pins_height() : 0;
    if (g.pins != nullptr) {
        place(g.pins, g.pad, top, r.right - 2 * g.pad, taken);
        ShowWindow(g.pins, grid ? SW_SHOWNA : SW_HIDE);
    }
    place(g.list, g.pad, top + taken, r.right - 2 * g.pad, std::max(bottom - top - taken, 0));
}

void collect(const std::filesystem::path& folder, std::vector<tb::Program>& out) {
    std::error_code ec;
    std::filesystem::recursive_directory_iterator it(folder, std::filesystem::directory_options::skip_permission_denied, ec);
    for (const std::filesystem::recursive_directory_iterator end; !ec && it != end && out.size() < 2000; it.increment(ec)) {
        if (it.depth() > 4) {
            it.disable_recursion_pending();
            continue;
        }
        const std::wstring file = it->path().filename().native();
        if (it->is_regular_file(ec) && tb::start_worthy(file)) {
            out.push_back({tb::program_name(file), it->path().native()});
        }
    }
}

std::filesystem::path known(REFKNOWNFOLDERID id) {
    wil::unique_cotaskmem_string path;
    return SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &path)) ? std::filesystem::path(path.get()) : std::filesystem::path();
}

void show_matches() {
    wchar_t typed[128] = {};
    GetWindowTextW(g.find, typed, 128);
    lay_out_list();
    g.pin_focus.reset();
    g.in_list = false;
    if (g.pins != nullptr) {
        InvalidateRect(g.pins, nullptr, FALSE);
    }
    g.shown = tb::find_programs(g.programs, typed);
    set_row_count(g.list, g.shown.size());
    if (!g.shown.empty()) {
        select_row(g.list, 0);
    }
}

void start_selected() {
    const auto row = selected_row(g.list);
    if (!row || *row >= g.shown.size()) {
        return;
    }
    const std::wstring path = g.programs[g.shown[*row]].path;
    DestroyWindow(g.main);
    ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void start_pin(std::size_t pin) {
    if (pin >= g.pinned.size()) {
        return;
    }
    const std::wstring path = g.pinned[pin].path;
    DestroyWindow(g.main);
    ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

/// The arrow keys in the box while the grid shows: down into the grid, through it, and on into the list; up the same way back.
/// False: the key is not the grid's, the box or the list takes it.
bool grid_key(WPARAM key) {
    if (g.pins == nullptr || !IsWindowVisible(g.pins) || pins_shown() == 0) {
        return false;
    }
    const auto first_row_chosen = [] { return selected_row(g.list).value_or(0) == 0; };
    if (g.in_list) {
        if (key != VK_UP || !first_row_chosen()) {
            return false;
        }
        g.in_list = false;
        g.pin_focus = (pins_shown() - 1) / kPinColumns * kPinColumns; // the first of the last row
    } else if (!g.pin_focus) {
        if (key != VK_DOWN) {
            return false;
        }
        g.pin_focus = 0;
    } else if (key == VK_DOWN || key == VK_UP || key == VK_LEFT || key == VK_RIGHT) {
        const tb::Step step = key == VK_DOWN ? tb::Step::down : key == VK_UP ? tb::Step::up : key == VK_LEFT ? tb::Step::left : tb::Step::right;
        g.pin_focus = tb::grid_step(*g.pin_focus, step, kPinColumns, pins_shown());
        g.in_list = !g.pin_focus && key == VK_DOWN;
    } else {
        return false;
    }
    InvalidateRect(g.pins, nullptr, FALSE);
    return true;
}

void open_settings() {
    DestroyWindow(g.main);
    // our own Settings when it stands beside this program, Windows' otherwise
    wchar_t self[MAX_PATH] = {};
    if (const DWORD n = GetModuleFileNameW(nullptr, self, MAX_PATH); n > 0 && n < MAX_PATH) {
        const std::filesystem::path own = std::filesystem::path(self).parent_path() / L"wincpp-settings.exe";
        std::error_code ec;
        if (std::filesystem::exists(own, ec)) {
            ShellExecuteW(nullptr, L"open", own.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            return;
        }
    }
    ShellExecuteW(nullptr, L"open", L"ms-settings:", nullptr, nullptr, SW_SHOWNORMAL);
}

/// A click on the person's name: lock, or sign out.
void user_menu() {
    const std::wstring items[] = {std::wstring(t(Text::tb_start_lock)), std::wstring(t(Text::tb_start_sign_out))};
    RECT at{};
    GetWindowRect(g.user, &at);
    g.busy = true;
    const auto picked = pick(g.main, items, std::nullopt, at.left, at.top - px(80));
    const bool sure = picked && *picked == 1 && confirm(g.main, t(Text::tb_start_ask_sign_out));
    g.busy = false;
    if (!picked || (*picked == 1 && !sure)) {
        SetFocus(g.find);
        return;
    }
    DestroyWindow(g.main);
    if (*picked == 0) {
        LockWorkStation();
    } else {
        ExitWindowsEx(EWX_LOGOFF, SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED);
    }
}

void power_menu() {
    const std::wstring items[] = {std::wstring(t(Text::tb_start_lock)), std::wstring(t(Text::tb_start_sleep)), std::wstring(t(Text::tb_start_restart)), std::wstring(t(Text::tb_start_shut_down))};
    RECT at{};
    GetWindowRect(g.power, &at);
    g.busy = true;
    const auto picked = pick(g.main, items, std::nullopt, at.left, at.top);
    // restarting and shutting down close everybody's work: asked once more, with the way out as the default
    const bool sure = picked && *picked >= 2 && confirm(g.main, t(*picked == 2 ? Text::tb_start_ask_restart : Text::tb_start_ask_shut_down));
    g.busy = false;
    if (!picked) {
        return;
    }
    if (*picked >= 2 && !sure) {
        SetFocus(g.find);
        return;
    }
    DestroyWindow(g.main);
    if (*picked == 0) {
        LockWorkStation();
    } else if (*picked == 1) {
        SetSuspendState(FALSE, FALSE, FALSE);
    } else {
        // Windows' own tool: it asks the running programs to save, as the Windows Start menu does
        wchar_t system[MAX_PATH] = {};
        if (const UINT n = GetSystemDirectoryW(system, MAX_PATH); n > 0 && n < MAX_PATH) {
            const std::wstring tool = std::wstring(system) + L"\\shutdown.exe";
            ShellExecuteW(nullptr, L"open", tool.c_str(), *picked == 2 ? L"/r /t 0" : L"/s /t 0", nullptr, SW_HIDE);
        }
    }
}

void paint_pins(HDC dc, const RECT& r) {
    const Palette& p = palette();
    fill(dc, r, p.bg);
    const wil::unique_hfont strong = make_font(font_face(current_style()), 10, FW_SEMIBOLD), plain = make_font(font_face(current_style()), 9);
    const HGDIOBJ before = SelectObject(dc, strong.get());
    const int head = px(kPinHead), cell_h = px(kPinCell), cell_w = (r.right - r.left) / static_cast<int>(kPinColumns);
    label(dc, t(Text::tb_start_pinned), RECT{r.left + px(4), r.top, r.right, r.top + head}, p.text, DT_LEFT | DT_NOPREFIX);
    label(dc, t(Text::tb_start_all), RECT{r.left + px(4), r.bottom - head, r.right, r.bottom}, p.text, DT_LEFT | DT_NOPREFIX);
    SelectObject(dc, plain.get());
    for (std::size_t i = 0; i < pins_shown(); ++i) {
        const int x = r.left + static_cast<int>(i % kPinColumns) * cell_w, y = r.top + head + static_cast<int>(i / kPinColumns) * cell_h;
        if (g.pin_focus == i) { // where the arrow keys stand: Enter starts it
            round_rect(dc, RECT{x + px(2), y + px(2), x + cell_w - px(2), y + cell_h - px(2)}, px(8), mix(p.bg, p.text, 0.1F), mix(p.bg, p.text, 0.6F));
        } else if (g.pin_hover == i) {
            round_rect(dc, RECT{x + px(2), y + px(2), x + cell_w - px(2), y + cell_h - px(2)}, px(8), mix(p.bg, p.text, 0.08F));
        }
        const int icon = px(32);
        if (i < g.pin_icons.size() && g.pin_icons[i]) {
            DrawIconEx(dc, x + (cell_w - icon) / 2, y + px(12), g.pin_icons[i].get(), icon, icon, 0, nullptr, DI_NORMAL);
        }
        label(dc, g.pinned[i].name, RECT{x + px(4), y + px(50), x + cell_w - px(4), y + cell_h - px(6)}, p.text, DT_CENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    }
    SelectObject(dc, before);
}

std::optional<std::size_t> pin_under(HWND h, LPARAM lp) {
    RECT r{};
    GetClientRect(h, &r);
    return tb::grid_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp) - px(kPinHead), r.right / static_cast<int>(kPinColumns), px(kPinCell), kPinColumns, pins_shown());
}

LRESULT CALLBACK pins_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint_buffered(h, [](HDC dc, const RECT& r) { paint_pins(dc, r); });
        return 0;
    case WM_PRINTCLIENT: {
        RECT r{};
        GetClientRect(h, &r);
        paint_pins(reinterpret_cast<HDC>(wp), r);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (!g.pin_tracking) {
            TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, h, 0};
            g.pin_tracking = TrackMouseEvent(&track) != FALSE;
        }
        if (const auto now = pin_under(h, lp); now != g.pin_hover) {
            g.pin_hover = now;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSELEAVE:
        g.pin_tracking = false;
        g.pin_hover.reset();
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP:
        if (const auto pin = pin_under(h, lp)) {
            start_pin(*pin);
        }
        return 0;
    case WM_DESTROY:
        g.pins = nullptr;
        g.pin_icons.clear();
        g.pin_hover.reset();
        g.pin_focus.reset();
        g.pin_tracking = false;
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

/// Typing stays in the box while the arrow keys walk the list under it.
LRESULT CALLBACK find_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_KEYDOWN) {
        if (wp == VK_ESCAPE) {
            DestroyWindow(g.main);
            return 0;
        }
        if (wp == VK_RETURN) {
            if (g.pin_focus) {
                start_pin(*g.pin_focus);
            } else {
                start_selected();
            }
            return 0;
        }
        if (grid_key(wp)) {
            return 0;
        }
        if (wp == VK_DOWN || wp == VK_UP || wp == VK_NEXT || wp == VK_PRIOR) {
            SendMessageW(g.list, msg, wp, lp);
            return 0;
        }
    }
    if (msg == WM_CHAR && (wp == VK_RETURN || wp == VK_ESCAPE)) {
        return 0; // no beep
    }
    return DefSubclassProc(h, msg, wp, lp);
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT:
        if (g.glass) {
            paint_glass(h, palette().bg, [](HDC dc, const RECT& r) { fill(dc, r, palette().bg); }); // all of it glass
            return 0;
        }
        break;
    case WM_ERASEBKGND:
        if (g.glass) {
            return 1;
        }
        break;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE && !g.busy) {
            DestroyWindow(h); // a click anywhere else closes the menu
        }
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == kFindId && HIWORD(wp) == EN_CHANGE) {
            show_matches();
        } else if (LOWORD(wp) == kSettingsId) {
            open_settings();
        } else if (LOWORD(wp) == kUserId) {
            user_menu();
        } else if (LOWORD(wp) == kPowerId) {
            power_menu();
        }
        return 0;
    case WM_NOTIFY: {
        const auto* n = reinterpret_cast<const NMHDR*>(lp);
        if (n->idFrom != kListId) {
            break;
        }
        if (n->code == LVN_GETDISPINFOW) {
            auto* info = reinterpret_cast<NMLVDISPINFOW*>(lp);
            const std::size_t row = static_cast<std::size_t>(info->item.iItem);
            if (row >= g.shown.size()) {
                return 0;
            }
            const std::size_t program = g.shown[row];
            if ((info->item.mask & LVIF_TEXT) != 0 && info->item.cchTextMax > 0) {
                const std::wstring& name = g.programs[program].name;
                const std::size_t fits = std::min(name.size(), static_cast<std::size_t>(info->item.cchTextMax) - 1);
                std::copy_n(name.data(), fits, info->item.pszText);
                info->item.pszText[fits] = L'\0';
            }
            if ((info->item.mask & LVIF_IMAGE) != 0) {
                // asked for the rows in sight only: a shortcut's icon takes a moment to find, hundreds would take long
                if (g.icons[program] < 0) {
                    SHFILEINFOW file{};
                    SHGetFileInfoW(g.programs[program].path.c_str(), 0, &file, sizeof(file), SHGFI_SYSICONINDEX | SHGFI_SMALLICON);
                    g.icons[program] = file.iIcon;
                }
                info->item.iImage = g.icons[program];
            }
            return 0;
        }
        if (n->code == NM_CLICK || n->code == NM_DBLCLK || n->code == NM_RETURN) {
            start_selected();
            return 0;
        }
        break;
    }
    case WM_DESTROY:
        g.main = nullptr;
        return 0;
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

} // namespace

void set_pins(std::vector<Pinned> pins) {
    for (Pinned& pin : pins) { // under the icons stand names, not file names
        pin.name = tb::program_name(pin.name);
        if (pin.name.size() > 4 && (pin.name.ends_with(L".exe") || pin.name.ends_with(L".EXE"))) {
            pin.name.resize(pin.name.size() - 4);
        }
    }
    g.pinned = std::move(pins);
}

void toggle(HWND bar) {
    if (g.main != nullptr) {
        DestroyWindow(g.main);
        return;
    }
    std::vector<tb::Program> own, shared;
    collect(known(FOLDERID_Programs), own);
    collect(known(FOLDERID_CommonPrograms), shared);
    g.programs = tb::arrange_programs(std::move(own), std::move(shared));
    g.icons.assign(g.programs.size(), -1);

    RECT bar_rect{};
    GetWindowRect(bar, &bar_rect);
    MONITORINFO screen = {sizeof(screen)};
    GetMonitorInfoW(MonitorFromWindow(bar, MONITOR_DEFAULTTONEAREST), &screen);
    const bool fluent = is_fluent(current_style());
    const int wanted_width = fluent ? kWideWidth : kWidth, wanted_height = fluent ? kWideHeight : kHeight;
    // Windows 11's menu stands over the middle of the bar, where its start button is
    const tb::Box at = tb::menu_place({bar_rect.left, bar_rect.top, bar_rect.right, bar_rect.bottom},
        {screen.rcMonitor.left, screen.rcMonitor.top, screen.rcMonitor.right, screen.rcMonitor.bottom}, px(wanted_width), px(wanted_height),
        fluent ? std::optional<long>((bar_rect.left + bar_rect.right) / 2) : std::nullopt);
    g.main = window(kClass, t(Text::tb_start_title), wanted_width, wanted_height, proc, WS_POPUP | (fluent ? 0 : WS_BORDER) | WS_CLIPCHILDREN, WS_EX_TOOLWINDOW | WS_EX_TOPMOST);
    if (g.main == nullptr) {
        return;
    }
    if (fluent) {
        const DWORD round = 2; // 33: the window's corners, 2: round (Windows 11; ignored before it)
        (void)DwmSetWindowAttribute(g.main, 33, &round, sizeof(round));
    }
    const int width = at.right - at.left, height = at.bottom - at.top, pad = px(fluent ? kWidePad : kPad), row = px(fluent ? 40 : kRow);
    g.find = ctl(g.main, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, kFindId);
    SendMessageW(g.find, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(t(Text::tb_start_find).data()));
    SendMessageW(g.find, EM_SETLIMITTEXT, 100, 0);
    SetWindowSubclass(g.find, find_proc, 1, 0);
    const Column columns[] = {{std::wstring(), wanted_width - 2 * (fluent ? kWidePad : kPad) - 26}};
    g.list = virtual_list(g.main, kListId, columns);
    SetWindowLongPtrW(g.list, GWL_STYLE, GetWindowLongPtrW(g.list, GWL_STYLE) | LVS_SHAREIMAGELISTS | LVS_NOCOLUMNHEADER | LVS_SINGLESEL);
    SHFILEINFOW file{};
    // the large icons make the rows higher: easier to hit, and what Windows 11's list of all programs looks like
    const auto icons = reinterpret_cast<HIMAGELIST>(SHGetFileInfoW(L"C:\\", FILE_ATTRIBUTE_DIRECTORY, &file, sizeof(file), SHGFI_SYSICONINDEX | (fluent ? SHGFI_LARGEICON : SHGFI_SMALLICON) | SHGFI_USEFILEATTRIBUTES));
    ListView_SetImageList(g.list, icons, LVSIL_SMALL);
    g.settings = ctl(g.main, L"BUTTON", t(Text::tb_start_settings), WS_TABSTOP, 0, kSettingsId);
    g.power = ctl(g.main, L"BUTTON", t(Text::tb_start_power), WS_TABSTOP, 0, kPowerId);
    set_kind(g.settings, Kind::flat);
    set_kind(g.power, Kind::flat);
    g.pad = pad;
    g.row = row;
    if (fluent && !g.pinned.empty()) {
        WNDCLASSW wc = {};
        wc.lpfnWndProc = pins_proc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kPinsClass;
        RegisterClassW(&wc);
        g.pins = CreateWindowExW(0, kPinsClass, L"", WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 0, 0, g.main, nullptr, wc.hInstance, nullptr);
        for (std::size_t i = 0; i < pins_shown(); ++i) {
            SHFILEINFOW info = {};
            SHGetFileInfoW(g.pinned[i].path.c_str(), 0, &info, sizeof(info), SHGFI_ICON | SHGFI_LARGEICON);
            g.pin_icons.emplace_back(info.hIcon);
        }
    }
    place(g.find, pad, pad, width - 2 * pad, row - px(fluent ? 8 : 6));
    g.user = nullptr;
    if (fluent) { // Windows 11's foot: who is signed in at the left, Settings and Power as pictures at the right
        wchar_t name[257] = {};
        DWORD length = static_cast<DWORD>(std::size(name));
        GetUserNameW(name, &length);
        g.user = ctl(g.main, L"BUTTON", name, WS_TABSTOP, 0, kUserId);
        set_kind(g.user, Kind::command);
        set_glyph(g.user, L'\xE77B');
        set_glyph(g.settings, L'\xE713');
        set_glyph(g.power, L'\xE7E8');
        set_tip(g.settings, t(Text::tb_start_settings));
        set_tip(g.power, t(Text::tb_start_power));
        place(g.user, pad - px(8), height - pad - row, std::min(command_width(g.user), width - 2 * pad - 2 * row), row);
        place(g.power, width - pad - row + px(8), height - pad - row, row, row);
        place(g.settings, width - pad - 2 * row + px(4), height - pad - row, row, row);
    } else {
        place(g.settings, pad, height - pad - row, (width - 3 * pad) / 2, row);
        place(g.power, 2 * pad + (width - 3 * pad) / 2, height - pad - row, (width - 3 * pad) / 2, row);
    }
    attach_theme(g.main);
    // glass as the bar has it: the menu is part of the taskbar
    const Look look = current_look();
    g.glass = glass_on(look, current_style()) && blur_behind(g.main, true, palette().bg, look.tint);
    if (g.glass) {
        paints_itself(g.main);
        for (const HWND child : {g.find, g.list, g.settings, g.power}) {
            see_through(child, true, look.tint);
        }
    }
    show_matches();
    SetWindowPos(g.main, HWND_TOPMOST, at.left, at.top, width, height, SWP_SHOWWINDOW);
    lay_out_list(); // once more at the size the menu really got
    SetForegroundWindow(g.main);
    SetFocus(g.find);
}

} // namespace wincpp::taskbar::start
