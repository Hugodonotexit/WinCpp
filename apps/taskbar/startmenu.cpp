#include "startmenu.h"

#include <algorithm>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <commctrl.h>
#include <commoncontrols.h>
#include <dwmapi.h>
#include <powrprof.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <windowsx.h>

#include <wil/com.h>
#include <wil/resource.h>

#include <wincpp/files.h>
#include <wincpp/text.h>
#include <wincpp/ui/gpu.h>
#include <wincpp/ui/look.h>
#include <wincpp/ui/place.h>
#include <wincpp/ui/surface.h>
#include <wincpp/ui/ui.h>

#include "barcore.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace tb = wincpp::taskbar;

namespace wincpp::taskbar::start {

namespace {

// The menu is one window that paints all of itself, against Surface: with the graphics card onto a see-through
// canvas with glass of our own where that works, with GDI otherwise. Nothing in it is a control of Windows, so
// the box keeps what is typed itself and the list scrolls by its own knob.

constexpr wchar_t kClass[] = L"WinCppStart";
constexpr UINT_PTR kCaret = 1;
constexpr std::size_t kGridColumns = 6, kGridRows = 2, kMostTyped = 100;
constexpr int kCell = 84, kGridHead = 32; // a cell's height, and the height of the words over and under the grid
constexpr int kWidth = 380, kHeight = 540, kPad = 10, kRow = 34;
constexpr int kWideWidth = 560, kWideHeight = 660, kWidePad = 24; // the Windows 11 look: a wider menu with more air

/// What the pointer is over, or was pressed on.
enum class Spot { none, find, recent, row, user, settings, power, knob };
struct Hot {
    Spot spot = Spot::none;
    std::size_t index = 0;
    bool operator==(const Hot&) const = default;
};

struct {
    HWND main = nullptr;
    bool glass = false;              // Windows' blur is behind the window (the GDI way)
    bool gpu = false;                // the window is a see-through one, drawn with the graphics card
    std::unique_ptr<gpu::Canvas> canvas;
    gpu::Picture ground;             // our own glass: the screen behind the menu through the shader
    std::vector<tb::Program> programs;
    std::vector<std::size_t> shown;  // the programs that match what is typed
    std::vector<tb::ListRow> rows;   // the list as it stands: those programs, under their letters while nothing is typed
    std::vector<std::wstring> history; // the paths started from here, newest first
    bool keep_history = true;        // false: the file is of a newer version and stays as it is
    std::vector<std::size_t> recent; // the grid: the newest of them, as places in `programs`
    bool busy = false;               // a menu or a question of ours is open: losing the focus to it does not close
    int pad = 0, row = 0;            // of the open menu, in pixels
    tb::Line box;                    // what is in the box, and where in it typing goes
    int box_scroll = 0;              // how far a text longer than the box is moved to the left, in pixels
    std::wstring user;               // who is signed in
    std::wstring tip_settings, tip_power; // the tooltip control keeps pointers into them
    bool caret = true;               // the box's caret is in its lit half
    std::size_t selected = 0;        // the program Enter starts, as a place in `shown`
    int scroll = 0;                  // how far the list is scrolled, in pixels
    Hot hover, pressed;
    bool tracking = false;
    std::optional<int> knob_drag;    // the knob is dragged: where in it the pointer holds it
    std::optional<std::size_t> grid_focus; // the recent program the arrow keys stand on
    bool in_list = false;            // the arrow keys have walked down past the grid into the list
    wil::unique_hfont strong, plain;
} g;

bool fluent() {
    return is_fluent(current_style());
}

int grid_height() {
    return px(kGridHead) * 2 + static_cast<int>(tb::grid_rows(g.recent.size(), kGridColumns, kGridRows)) * px(kCell);
}

int list_row() {
    return px(fluent() ? 40 : 28);
}

/// Where everything is, in the window.
struct Parts {
    RECT find{}, grid{}, list{}, user{}, settings{}, power{};
    bool has_grid = false;
};

Parts parts() {
    RECT r{};
    GetClientRect(g.main, &r);
    Parts at;
    const int pad = g.pad, row = g.row, foot = r.bottom - pad - row;
    at.find = RECT{pad, pad, r.right - pad, pad + row - px(fluent() ? 8 : 6)};
    // the grid over the list while nothing is typed; the list alone while a program is looked for
    at.has_grid = fluent() && !g.recent.empty() && g.box.text.empty();
    const int top = pad + row, bottom = std::max<int>(r.bottom - 2 * pad - row, top), taken = at.has_grid ? std::min(grid_height(), bottom - top) : 0;
    at.grid = RECT{pad, top, r.right - pad, top + taken};
    at.list = RECT{pad, top + taken, r.right - pad, bottom};
    if (fluent()) { // Windows 11's foot: who is signed in at the left, Settings and Power as pictures at the right
        at.power = RECT{r.right - pad - row + px(8), foot, r.right - pad + px(8), foot + row};
        at.settings = RECT{at.power.left - row - px(4), foot, at.power.left - px(4), foot + row};
        at.user = RECT{pad - px(8), foot, std::max<LONG>(at.settings.left - px(8), pad), foot + row};
    } else {
        const int half = (r.right - 3 * pad) / 2;
        at.settings = RECT{pad, foot, pad + half, foot + row};
        at.power = RECT{2 * pad + half, foot, 2 * pad + 2 * half, foot + row};
    }
    return at;
}

int list_view(const Parts& at) {
    return at.list.bottom - at.list.top;
}

int list_content() {
    return static_cast<int>(g.rows.size()) * list_row();
}

Knob list_knob(const Parts& at) {
    return scroll_knob(g.scroll, list_content(), list_view(at), list_view(at), px(28));
}

void redraw() {
    if (g.main != nullptr) {
        InvalidateRect(g.main, nullptr, FALSE);
    }
}

void scroll_to(int scroll) {
    const int most = std::max(list_content() - list_view(parts()), 0);
    g.scroll = std::clamp(scroll, 0, most);
    redraw();
}

/// Makes the program at `row` of those shown the chosen one and brings it into view, with its heading when it is
/// the first under one.
void choose(std::size_t row) {
    if (g.shown.empty()) {
        g.selected = 0;
        return;
    }
    g.selected = std::min(row, g.shown.size() - 1);
    const auto line = std::find(g.rows.begin(), g.rows.end(), tb::ListRow{0, g.selected});
    const int at = static_cast<int>(line - g.rows.begin()), high = list_row(), view = list_view(parts());
    const int top = (at > 0 && g.rows[static_cast<std::size_t>(at) - 1].heading != 0 ? at - 1 : at) * high, bottom = (at + 1) * high;
    scroll_to(top < g.scroll ? top : bottom > g.scroll + view ? bottom - view : g.scroll);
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

constexpr std::wstring_view kAppsFolder = L"shell:AppsFolder\\";

/// The apps from the Store (Snipping Tool, Calculator, Photos): they have no shortcut in the Start menu folders,
/// Windows lists them in a folder of its own, each by the id it is started with. Asking takes a fifth of a second
/// and more: it is done beside the menu, never while it opens (store_apps()).
std::vector<tb::Program> read_store_apps() {
    std::vector<tb::Program> apps;
    wil::com_ptr_nothrow<IShellItem> folder;
    wil::com_ptr_nothrow<IEnumShellItems> items;
    if (FAILED(SHCreateItemFromParsingName(L"shell:AppsFolder", nullptr, IID_PPV_ARGS(&folder))) || FAILED(folder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&items)))) {
        return apps;
    }
    for (wil::com_ptr_nothrow<IShellItem> item; apps.size() < 2000 && items->Next(1, &item, nullptr) == S_OK; item.reset()) {
        wil::unique_cotaskmem_string name, id;
        // "family!app" is a Store app; the others in that folder are the shortcuts collect() has found already
        if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name)) && SUCCEEDED(item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &id)) && wcschr(id.get(), L'!') != nullptr &&
            name.get()[0] != L'\0') {
            apps.push_back({name.get(), std::wstring(kAppsFolder) + id.get()});
        }
    }
    return apps;
}

/// The Store apps as they were last read, and the reading of them on a thread of its own.
struct {
    std::mutex lock;
    std::vector<tb::Program> list;
    ULONGLONG read_at = 0; // GetTickCount64; 0: not yet
    bool reading = false;
    HWND tell = nullptr;   // a bar: it gets apps_message() when a reading is done
} g_apps;

void read_apps_beside() {
    {
        const std::lock_guard guard(g_apps.lock);
        if (g_apps.reading) {
            return;
        }
        g_apps.reading = true;
    }
    std::thread([] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); // the shell's folders want it
        std::vector<tb::Program> found = read_store_apps();
        if (SUCCEEDED(com)) {
            CoUninitialize();
        }
        HWND tell = nullptr;
        {
            const std::lock_guard guard(g_apps.lock);
            if (!found.empty() || g_apps.read_at == 0) { // a reading that failed leaves the apps known before
                g_apps.list = std::move(found);
            }
            g_apps.read_at = GetTickCount64();
            g_apps.reading = false;
            tell = g_apps.tell;
        }
        if (tell != nullptr) {
            PostMessageW(tell, apps_message(), 0, 0);
        }
    }).detach();
}

/// What is known of the Store apps now. Read again beside the menu when that is older than five minutes: such an
/// app is installed rarely, and apps_came() brings a new one into the open menu.
std::vector<tb::Program> store_apps(HWND bar) {
    bool old = false;
    std::vector<tb::Program> apps;
    {
        const std::lock_guard guard(g_apps.lock);
        if (bar != nullptr) {
            g_apps.tell = bar;
        }
        old = g_apps.read_at == 0 || GetTickCount64() - g_apps.read_at >= 5 * 60 * 1000;
        apps = g_apps.list;
    }
    if (old) {
        read_apps_beside();
    }
    return apps;
}

std::filesystem::path known(REFKNOWNFOLDERID id) {
    wil::unique_cotaskmem_string path;
    return SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &path)) ? std::filesystem::path(path.get()) : std::filesystem::path();
}

/// What the list and the grid hold for what is typed.
void lay_out() {
    g.shown = tb::find_programs(g.programs, g.box.text);
    // under letters while nothing is typed; what is looked for stands in the order it was found
    g.rows = g.box.text.empty() ? tb::under_headings(g.programs, g.shown) : tb::plain_rows(g.shown.size());
    g.recent = tb::recent_programs(g.programs, g.history, kGridColumns * kGridRows);
}

std::filesystem::path history_file() {
    const std::filesystem::path local = known(FOLDERID_LocalAppData);
    return local.empty() ? local : local / L"WinCpp" / L"start-history.txt";
}

void load_history() {
    const std::filesystem::path file = history_file();
    const auto bytes = file.empty() ? Result<std::optional<std::string>>(std::optional<std::string>()) : read_file(file);
    g.history.clear();
    g.keep_history = !file.empty() && bytes;
    if (bytes && bytes.value()) {
        auto list = tb::parse_recent(*bytes.value());
        g.keep_history = list.has_value();
        g.history = std::move(list).value_or(std::vector<std::wstring>());
    }
}

/// The program is the newest of the recent ones from now on.
void note(const std::wstring& path) {
    if (!g.keep_history) {
        return;
    }
    tb::remember(g.history, path);
    const std::filesystem::path file = history_file();
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    (void)write_file_atomic(file, tb::format_recent(g.history)); // without it the menu still starts programs
}

void show_matches() {
    g.grid_focus.reset();
    g.in_list = false;
    lay_out();
    g.selected = 0;
    g.scroll = 0;
    g.hover = {};
    redraw();
}

void shut() {
    if (g.main != nullptr) {
        DestroyWindow(g.main);
    }
}

/// Starts what a row or a cell of the grid names. A Store app is started by its id through Windows' activation manager: opened
/// as a path it is handed to Explorer, which answers "class not registered" when it is not the shell.
void open_program(const std::wstring& path) {
    if (path.starts_with(kAppsFolder)) {
        DWORD process = 0;
        const auto manager = wil::CoCreateInstanceNoThrow<IApplicationActivationManager>(CLSID_ApplicationActivationManager, CLSCTX_LOCAL_SERVER);
        if (manager && SUCCEEDED(manager->ActivateApplication(path.c_str() + kAppsFolder.size(), nullptr, AO_NONE, &process))) {
            return;
        }
    }
    ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void start_row(std::size_t row) {
    if (row >= g.shown.size()) {
        return;
    }
    const std::wstring path = g.programs[g.shown[row]].path;
    shut();
    note(path);
    open_program(path);
}

void start_recent(std::size_t cell) {
    if (cell >= g.recent.size()) {
        return;
    }
    const std::wstring path = g.programs[g.recent[cell]].path;
    shut();
    note(path);
    open_program(path);
}

/// A right click on a program: open it, or open it with administrator rights, which Windows asks about.
void program_menu(const Hot& at, int x, int y) {
    const std::vector<std::size_t>& from = at.spot == Spot::recent ? g.recent : g.shown;
    if ((at.spot != Spot::recent && at.spot != Spot::row) || at.index >= from.size()) {
        return;
    }
    const std::wstring path = g.programs[from[at.index]].path;
    std::vector<std::wstring> items = {std::wstring(t(Text::fm_m_open))};
    if (!path.starts_with(kAppsFolder)) { // a Store app has no such start
        items.emplace_back(t(Text::la_m_admin));
    }
    POINT where{x, y};
    ClientToScreen(g.main, &where);
    g.busy = true;
    const auto picked = pick(g.main, items, std::nullopt, where.x, where.y);
    g.busy = false;
    if (g.main == nullptr) {
        return;
    }
    if (!picked) {
        SetFocus(g.main);
        return;
    }
    shut();
    note(path);
    if (*picked == 0) {
        open_program(path);
    } else {
        ShellExecuteW(nullptr, L"runas", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

/// The arrow keys while the grid shows: down into the grid, through it, and on into the list; up the same way back.
/// False: the key is not the grid's, the list takes it.
bool grid_key(WPARAM key) {
    if (!parts().has_grid) {
        return false;
    }
    if (g.in_list) {
        if (key != VK_UP || g.selected != 0) {
            return false;
        }
        g.in_list = false;
        g.grid_focus = (g.recent.size() - 1) / kGridColumns * kGridColumns; // the first of the last row
    } else if (!g.grid_focus) {
        if (key != VK_DOWN) {
            return false;
        }
        g.grid_focus = 0;
    } else if (key == VK_DOWN || key == VK_UP || key == VK_LEFT || key == VK_RIGHT) {
        const tb::Step step = key == VK_DOWN ? tb::Step::down : key == VK_UP ? tb::Step::up : key == VK_LEFT ? tb::Step::left : tb::Step::right;
        g.grid_focus = tb::grid_step(*g.grid_focus, step, kGridColumns, g.recent.size());
        g.in_list = !g.grid_focus && key == VK_DOWN;
    } else {
        return false;
    }
    redraw();
    return true;
}

void open_settings() {
    shut();
    // our own Settings when it is installed, Windows' otherwise: that one shows only its splash without Explorer
    wchar_t self[MAX_PATH] = {};
    if (const DWORD n = GetModuleFileNameW(nullptr, self, MAX_PATH); n > 0 && n < MAX_PATH) {
        const std::filesystem::path here = std::filesystem::path(self).parent_path();
        std::error_code ec;
        for (const std::filesystem::path& own : {here.parent_path() / L"settings" / L"wincpp-settings.exe", here / L"wincpp-settings.exe"}) { // installed, or in a build folder
            if (std::filesystem::exists(own, ec)) {
                ShellExecuteW(nullptr, L"open", own.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                return;
            }
        }
    }
    ShellExecuteW(nullptr, L"open", L"ms-settings:", nullptr, nullptr, SW_SHOWNORMAL);
}

POINT on_screen(const RECT& r) {
    POINT at{r.left, r.top};
    ClientToScreen(g.main, &at);
    return at;
}

/// A click on the person's name: lock, or sign out.
void user_menu() {
    const std::wstring items[] = {std::wstring(t(Text::tb_start_lock)), std::wstring(t(Text::tb_start_sign_out))};
    const POINT at = on_screen(parts().user);
    g.busy = true;
    const auto picked = pick(g.main, items, std::nullopt, at.x, at.y - px(80));
    const bool sure = picked && *picked == 1 && confirm(g.main, t(Text::tb_start_ask_sign_out));
    g.busy = false;
    if (!picked || (*picked == 1 && !sure)) {
        SetFocus(g.main);
        return;
    }
    shut();
    if (*picked == 0) {
        LockWorkStation();
    } else {
        ExitWindowsEx(EWX_LOGOFF, SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED);
    }
}

void power_menu() {
    const std::wstring items[] = {std::wstring(t(Text::tb_start_lock)), std::wstring(t(Text::tb_start_sleep)), std::wstring(t(Text::tb_start_restart)), std::wstring(t(Text::tb_start_shut_down))};
    const POINT at = on_screen(parts().power);
    g.busy = true;
    const auto picked = pick(g.main, items, std::nullopt, at.x, at.y);
    // restarting and shutting down close everybody's work: asked once more, with the way out as the default
    const bool sure = picked && *picked >= 2 && confirm(g.main, t(*picked == 2 ? Text::tb_start_ask_restart : Text::tb_start_ask_shut_down));
    g.busy = false;
    if (!picked) {
        SetFocus(g.main);
        return;
    }
    if (*picked >= 2 && !sure) {
        SetFocus(g.main);
        return;
    }
    shut();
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

bool inside(const RECT& r, int x, int y) {
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

Hot spot_at(int x, int y) {
    const Parts at = parts();
    if (inside(at.find, x, y)) {
        return {Spot::find, 0};
    }
    if (fluent() && inside(at.user, x, y)) {
        return {Spot::user, 0};
    }
    if (inside(at.settings, x, y)) {
        return {Spot::settings, 0};
    }
    if (inside(at.power, x, y)) {
        return {Spot::power, 0};
    }
    if (at.has_grid && inside(at.grid, x, y)) {
        const auto cell = tb::grid_at(x - at.grid.left, y - at.grid.top - px(kGridHead), (at.grid.right - at.grid.left) / static_cast<int>(kGridColumns), px(kCell), kGridColumns, g.recent.size());
        return cell ? Hot{Spot::recent, *cell} : Hot{};
    }
    if (inside(at.list, x, y)) {
        if (x >= at.list.right - px(14) && list_knob(at).length > 0) {
            return {Spot::knob, 0};
        }
        const std::size_t row = static_cast<std::size_t>((y - at.list.top + g.scroll) / list_row());
        return row < g.rows.size() && g.rows[row].heading == 0 ? Hot{Spot::row, g.rows[row].shown} : Hot{};
    }
    return {};
}

/// The icon Windows has for a file, without the arrow it lays over a shortcut's: in the Start menu everything is
/// a shortcut. `big`: 32 pixels, or 48 where the screen's scale would stretch those; otherwise 16.
wil::unique_hicon shell_icon(const std::wstring& path, bool big) {
    if (path.starts_with(kAppsFolder)) { // a Store app has no file to ask for: its picture comes as a bitmap
        const int side = big ? px(32) : px(16);
        wil::com_ptr_nothrow<IShellItemImageFactory> factory;
        wil::unique_hbitmap colour;
        if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&factory))) || FAILED(factory->GetImage(SIZE{side, side}, SIIGBF_ICONONLY, &colour))) {
            return {};
        }
        const wil::unique_hbitmap mask(CreateBitmap(side, side, 1, 1, nullptr));
        ICONINFO made = {};
        made.fIcon = TRUE;
        made.hbmColor = colour.get();
        made.hbmMask = mask.get();
        return wil::unique_hicon(mask ? CreateIconIndirect(&made) : nullptr);
    }
    SHFILEINFOW file{};
    if (SHGetFileInfoW(path.c_str(), 0, &file, sizeof(file), SHGFI_SYSICONINDEX) == 0) {
        return {};
    }
    wil::com_ptr_nothrow<IImageList> list;
    HICON icon = nullptr;
    if (FAILED(SHGetImageList(big ? (px(32) > 36 ? SHIL_EXTRALARGE : SHIL_LARGE) : SHIL_SMALL, IID_PPV_ARGS(&list))) || FAILED(list->GetIcon(file.iIcon, ILD_TRANSPARENT, &icon))) {
        return {};
    }
    return wil::unique_hicon(icon);
}

/// The pictures of programs, by path and size. Kept from one opening of the menu to the next: a shortcut's
/// icon takes a moment to find, and the same rows are in sight every time. Asked for the rows in sight only.
std::map<std::pair<std::wstring, bool>, wil::unique_hicon> g_kept;
int g_kept_scale = 0;       // the pixels of a 32-pixel icon they were made for
ULONGLONG g_kept_since = 0;

HICON kept_icon(const std::wstring& path, bool big) {
    constexpr ULONGLONG kOld = 6ULL * 60 * 60 * 1000; // a program that was updated may have another picture
    const ULONGLONG now = GetTickCount64();
    if (g_kept_scale != px(32) || g_kept.size() > 600 || now - g_kept_since > kOld) {
        g_kept.clear();
        g_kept_scale = px(32);
        g_kept_since = now;
        if (g.canvas) {
            g.canvas->forget_icons(); // a handle that is gone can come to mean another picture
        }
    }
    auto at = g_kept.find({path, big});
    if (at == g_kept.end()) {
        at = g_kept.emplace(std::pair{path, big}, shell_icon(path, big)).first;
    }
    return at->second.get();
}

HICON icon_of(std::size_t program) {
    return kept_icon(g.programs[program].path, fluent());
}

/// Where the box's text stands.
RECT box_words(const Parts& at) {
    return RECT{at.find.left + px(36), at.find.top, at.find.right - px(8), at.find.bottom};
}

/// A click in the box: the caret goes between the two characters nearest to it.
void caret_to(int x) {
    const RECT words = box_words(parts());
    const int wanted = x - words.left + g.box_scroll;
    const std::wstring& text = g.box.text;
    std::vector<int> ends(text.size());
    SIZE all{};
    const wil::unique_hdc_window dc(GetDC(g.main));
    const auto font = wil::SelectObject(dc.get(), g.plain.get());
    if (text.empty() || !GetTextExtentExPointW(dc.get(), text.data(), static_cast<int>(text.size()), 0, nullptr, ends.data(), &all)) {
        g.box.caret = wanted <= 0 ? 0 : text.size();
        return;
    }
    std::size_t best = 0;
    int nearest = std::abs(wanted);
    for (std::size_t i = 0; i < text.size(); ++i) {
        const bool inside_pair = text[i] >= 0xD800 && text[i] <= 0xDBFF; // never between the halves of one character
        if (const int away = std::abs(wanted - ends[i]); away < nearest && !inside_pair) {
            nearest = away;
            best = i + 1;
        }
    }
    g.box.caret = best;
}

/// `background`: false when the menu's ground (glass, or a rounded sheet) is drawn already.
void paint(Surface& s, const RECT& r, bool background) {
    const Palette& p = palette();
    const bool wide = fluent();
    const Colour soft = mix(p.bg, p.text, 0.10F), softer = mix(p.bg, p.text, 0.06F), edge = mix(p.bg, p.text, 0.18F);
    if (background) {
        s.fill(r, p.bg);
    }
    const Parts at = parts();
    const int corner = px(wide ? 8 : 4);

    // the box: a looking glass, what is typed (or what to type), the caret
    s.round(at.find, corner, softer, g.hover.spot == Spot::find ? mix(p.bg, p.text, 0.3F) : edge);
    s.glyph(L"\xE721", RECT{at.find.left, at.find.top, at.find.left + px(36), at.find.bottom}, p.dim, 10);
    const RECT words = box_words(at);
    if (g.box.text.empty()) {
        g.box_scroll = 0;
        s.label(t(Text::tb_start_find), words, p.dim, DT_END_ELLIPSIS, g.plain.get());
    }
    // a text longer than the box is moved so that the caret stays in sight
    const int view = words.right - words.left, caret_at = s.width(std::wstring_view(g.box.text).substr(0, std::min(g.box.caret, g.box.text.size())), g.plain.get());
    g.box_scroll = std::clamp(g.box_scroll, std::max(caret_at - view + px(2), 0), caret_at);
    s.clip(words);
    if (!g.box.text.empty()) {
        s.label(g.box.text, RECT{words.left - g.box_scroll, words.top, words.left - g.box_scroll + s.width(g.box.text, g.plain.get()) + px(4), words.bottom}, p.text, 0, g.plain.get());
    }
    if (g.caret) {
        const int x = words.left + caret_at - g.box_scroll, middle = (words.top + words.bottom) / 2;
        s.fill(RECT{x, middle - px(8), x + std::max(px(1), 1), middle + px(8)}, p.text);
    }
    s.unclip();

    if (at.has_grid) {
        const int head = px(kGridHead), cell_h = px(kCell), cell_w = (at.grid.right - at.grid.left) / static_cast<int>(kGridColumns);
        s.label(t(Text::tb_start_recent), RECT{at.grid.left + px(4), at.grid.top, at.grid.right, at.grid.top + head}, p.text, 0, g.strong.get());
        s.label(t(Text::tb_start_all), RECT{at.grid.left + px(4), at.grid.bottom - head, at.grid.right, at.grid.bottom}, p.text, 0, g.strong.get());
        for (std::size_t i = 0; i < g.recent.size(); ++i) {
            const int x = at.grid.left + static_cast<int>(i % kGridColumns) * cell_w, y = at.grid.top + head + static_cast<int>(i / kGridColumns) * cell_h;
            const RECT cell{x + px(2), y + px(2), x + cell_w - px(2), y + cell_h - px(2)};
            if (g.grid_focus == i) { // where the arrow keys stand: Enter starts it
                s.round(cell, px(8), soft, mix(p.bg, p.text, 0.6F));
            } else if (g.hover == Hot{Spot::recent, i}) {
                s.round(cell, px(8), softer);
            }
            const int icon = px(32);
            if (const HICON picture = kept_icon(g.programs[g.recent[i]].path, true)) {
                s.icon(picture, x + (cell_w - icon) / 2, y + px(12), icon);
            }
            s.label(g.programs[g.recent[i]].name, RECT{x + px(4), y + px(48), x + cell_w - px(4), y + cell_h - px(8)}, p.text, DT_CENTER | DT_END_ELLIPSIS, g.plain.get());
        }
    }

    // the list: only the rows in sight, cut at its edges
    if (at.list.bottom > at.list.top) {
        const int high = list_row(), icon = px(wide ? 28 : 16);
        const Knob knob = list_knob(at);
        const int right = at.list.right - (knob.length > 0 ? px(14) : 0);
        s.clip(at.list);
        for (std::size_t row = static_cast<std::size_t>(g.scroll / high); row < g.rows.size(); ++row) {
            const int top = at.list.top + static_cast<int>(row) * high - g.scroll;
            if (top >= at.list.bottom) {
                break;
            }
            if (g.rows[row].heading != 0) { // the letter stands over the pictures of its programs
                s.label(std::wstring_view(&g.rows[row].heading, 1), RECT{at.list.left + px(12), top, right, top + high}, p.dim, 0, g.strong.get());
                continue;
            }
            const std::size_t i = g.rows[row].shown;
            const RECT line{at.list.left, top + px(1), right, top + high - px(1)};
            const bool chosen = i == g.selected && !g.grid_focus;
            if (chosen || g.hover == Hot{Spot::row, i}) {
                s.round(line, corner, chosen ? soft : softer);
            }
            if (chosen) {
                s.round(RECT{line.left, top + high / 2 - px(8), line.left + px(3), top + high / 2 + px(8)}, px(3), p.accent); // Windows 11's mark of the chosen row
            }
            const std::size_t program = g.shown[i];
            if (const HICON picture = icon_of(program)) {
                s.icon(picture, line.left + px(12), top + (high - icon) / 2, icon);
            }
            s.label(g.programs[program].name, RECT{line.left + px(12) + icon + px(12), top, line.right - px(8), top + high}, p.text, DT_END_ELLIPSIS, g.plain.get());
        }
        s.unclip();
        if (knob.length > 0) { // thin until the pointer comes to it
            const bool held = g.hover.spot == Spot::knob || g.knob_drag.has_value();
            const int thick = px(held ? 6 : 3), x = at.list.right - px(held ? 9 : 7);
            s.round(RECT{x, at.list.top + knob.start, x + thick, at.list.top + knob.start + knob.length}, thick, mix(p.bg, p.text, held ? 0.5F : 0.3F));
        }
    }

    // the foot
    const auto hot = [&](Spot spot) { return g.hover.spot == spot || g.pressed.spot == spot; };
    if (wide) {
        if (hot(Spot::user)) {
            const RECT fit{at.user.left, at.user.top, std::min<LONG>(at.user.right, at.user.left + px(44) + s.width(g.user, g.plain.get()) + px(12)), at.user.bottom};
            s.round(fit, corner, softer);
        }
        s.glyph(L"\xE77B", RECT{at.user.left, at.user.top, at.user.left + px(40), at.user.bottom}, p.text, 12);
        s.label(g.user, RECT{at.user.left + px(44), at.user.top, at.user.right, at.user.bottom}, p.text, DT_END_ELLIPSIS, g.plain.get());
        const auto picture = [&](Spot spot, const RECT& where, std::wstring_view glyph) {
            if (hot(spot)) {
                s.round(where, corner, softer);
            }
            s.glyph(glyph, where, p.text, 12);
        };
        picture(Spot::settings, at.settings, L"\xE713");
        picture(Spot::power, at.power, L"\xE7E8");
    } else {
        s.round(at.settings, corner, hot(Spot::settings) ? soft : softer, edge);
        s.label(t(Text::tb_start_settings), at.settings, p.text, DT_CENTER | DT_END_ELLIPSIS, g.plain.get());
        s.round(at.power, corner, hot(Spot::power) ? soft : softer, edge);
        s.label(t(Text::tb_start_power), at.power, p.text, DT_CENTER | DT_END_ELLIPSIS, g.plain.get());
    }
}

/// WM_PAINT of the menu as a see-through window.
void paint_gpu() {
    if (!g.canvas) {
        g.canvas = gpu::Canvas::make(g.main, true);
    }
    if (!g.canvas || !g.canvas->begin()) {
        return;
    }
    gpu::Canvas& canvas = *g.canvas;
    const RECT r{0, 0, canvas.size().cx, canvas.size().cy};
    canvas.clear_through();
    if (g.ground) {
        canvas.draw(g.ground, r);
    } else {
        canvas.round(r, static_cast<float>(px(fluent() ? 8 : 0)), palette().bg);
    }
    GpuSurface surface(canvas);
    paint(surface, r, false);
    if (!canvas.end()) { // the graphics card was taken away: the next paint starts over on a new one, without glass
        g.canvas.reset();
        g.ground.reset();
        gpu::forget();
        redraw();
    }
}

/// After the box changed: its text (the list is looked through again) or only the caret's place.
void box_changed(bool text) {
    g.caret = true;
    if (text) {
        show_matches();
    } else {
        redraw();
    }
}

void type(wchar_t c) {
    const wchar_t one[] = {c, 0};
    if (c == 8 ? tb::line_key(g.box, tb::LineKey::back) : c == 127 ? tb::line_key(g.box, tb::LineKey::word_back) : tb::line_insert(g.box, one, kMostTyped)) {
        box_changed(true);
    }
}

void paste() {
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT) || !OpenClipboard(g.main)) {
        return;
    }
    bool changed = false;
    if (const HANDLE data = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* text = static_cast<const wchar_t*>(GlobalLock(data))) {
            const std::size_t bytes = GlobalSize(data);
            changed = tb::line_insert(g.box, std::wstring_view(text, wcsnlen(text, bytes / sizeof(wchar_t))), kMostTyped);
            GlobalUnlock(data);
        }
    }
    CloseClipboard();
    if (changed) {
        box_changed(true);
    }
}

/// The keys that belong to the box while the arrow keys are not in the grid. False: not one of them.
bool box_key(WPARAM k, bool ctrl) {
    if (g.grid_focus) {
        return false;
    }
    std::optional<tb::LineKey> key;
    if (k == VK_LEFT) {
        key = ctrl ? tb::LineKey::word_left : tb::LineKey::left;
    } else if (k == VK_RIGHT) {
        key = ctrl ? tb::LineKey::word_right : tb::LineKey::right;
    } else if (k == VK_HOME && !ctrl) {
        key = tb::LineKey::home;
    } else if (k == VK_END && !ctrl) {
        key = tb::LineKey::end;
    } else if (k == VK_DELETE) {
        key = tb::LineKey::del;
    }
    if (!key) {
        return false;
    }
    const std::wstring before = g.box.text;
    if (tb::line_key(g.box, *key)) {
        box_changed(g.box.text != before);
    }
    return true;
}

void key(WPARAM k) {
    const bool ctrl = GetKeyState(VK_CONTROL) < 0;
    if (k == VK_ESCAPE) {
        shut();
    } else if (k == VK_RETURN) {
        if (g.grid_focus) {
            start_recent(*g.grid_focus);
        } else {
            start_row(g.selected);
        }
    } else if (k == 'V' && ctrl) {
        paste();
    } else if (box_key(k, ctrl) || grid_key(k)) {
        // the box or the grid took it
    } else if (!g.shown.empty() && (k == VK_DOWN || k == VK_UP || k == VK_NEXT || k == VK_PRIOR || (ctrl && (k == VK_HOME || k == VK_END)))) {
        const std::size_t page = static_cast<std::size_t>(std::max(list_view(parts()) / list_row(), 1)), last = g.shown.size() - 1, one = 1, none = 0;
        choose(k == VK_DOWN ? std::min(g.selected + 1, last) : k == VK_UP ? g.selected - std::min(g.selected, one) : k == VK_NEXT ? std::min(g.selected + page, last)
               : k == VK_PRIOR ? g.selected - std::min(g.selected, page) : k == VK_HOME ? none : last);
    }
}

void click(const Hot& at) {
    switch (at.spot) {
    case Spot::recent:
        start_recent(at.index);
        break;
    case Spot::row:
        start_row(at.index);
        break;
    case Spot::user:
        user_menu();
        break;
    case Spot::settings:
        open_settings();
        break;
    case Spot::power:
        power_menu();
        break;
    default:
        break;
    }
}

ULONGLONG g_closed_at = 0; // when the menu was last shut

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT:
        if (g.main != h) {
            break; // while it is being made
        }
        if (g.gpu) {
            ValidateRect(h, nullptr);
            paint_gpu();
        } else if (g.glass) {
            paint_glass(h, palette().bg, [](HDC dc, const RECT& r) {
                GdiSurface surface(dc);
                paint(surface, r, true);
            });
        } else {
            paint_buffered(h, [](HDC dc, const RECT& r) {
                GdiSurface surface(dc);
                paint(surface, r, true);
            });
        }
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE && !g.busy && g.main == h) {
            DestroyWindow(h); // a click anywhere else closes the menu
        }
        return 0;
    case WM_TIMER:
        if (wp == kCaret) {
            g.caret = !g.caret;
            redraw();
        }
        return 0;
    case WM_KEYDOWN:
        key(wp);
        return 0;
    case WM_CHAR:
        type(static_cast<wchar_t>(wp));
        return 0;
    case WM_MOUSEWHEEL:
        scroll_to(g.scroll - GET_WHEEL_DELTA_WPARAM(wp) * 3 * list_row() / WHEEL_DELTA);
        return 0;
    case WM_MOUSEMOVE: {
        if (!g.tracking) {
            TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, h, 0};
            g.tracking = TrackMouseEvent(&track) != FALSE;
        }
        if (g.knob_drag) {
            const Parts at = parts();
            scroll_to(scroll_of_knob(GET_Y_LPARAM(lp) - at.list.top - *g.knob_drag, list_content(), list_view(at), list_view(at), px(28)));
            return 0;
        }
        if (const Hot now = spot_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)); now != g.hover) {
            g.hover = now;
            redraw();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g.tracking = false;
        g.hover = {};
        redraw();
        return 0;
    case WM_LBUTTONDOWN: {
        g.pressed = spot_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        if (g.pressed.spot == Spot::find) {
            g.grid_focus.reset();
            caret_to(GET_X_LPARAM(lp));
            g.caret = true;
        }
        if (g.pressed.spot == Spot::knob) {
            const Parts at = parts();
            const Knob knob = list_knob(at);
            const int in_track = GET_Y_LPARAM(lp) - at.list.top;
            // on the knob: it is held where it was taken; beside it: its middle jumps under the pointer
            g.knob_drag = in_track >= knob.start && in_track < knob.start + knob.length ? in_track - knob.start : knob.length / 2;
            SetCapture(h);
            scroll_to(scroll_of_knob(in_track - *g.knob_drag, list_content(), list_view(at), list_view(at), px(28)));
        }
        redraw();
        return 0;
    }
    case WM_LBUTTONUP: {
        const Hot was = g.pressed;
        g.pressed = {};
        if (g.knob_drag) {
            g.knob_drag.reset();
            ReleaseCapture();
            redraw();
            return 0;
        }
        redraw();
        if (was.spot != Spot::none && was == spot_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp))) {
            click(was); // may close the menu: nothing of it is touched after this
        }
        return 0;
    }
    case WM_RBUTTONUP:
        program_menu(spot_at(GET_X_LPARAM(lp), GET_Y_LPARAM(lp)), GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;
    case WM_CAPTURECHANGED:
        g.knob_drag.reset();
        return 0;
    case WM_DESTROY:
        if (g.main == h) {
            KillTimer(h, kCaret);
            g.canvas.reset();
            g.ground.reset();
            g.box = {};
            g.box_scroll = 0;
            g.hover = g.pressed = {};
            g.knob_drag.reset();
            g.grid_focus.reset();
            g.tracking = g.in_list = false;
            g.main = nullptr;
            g_closed_at = GetTickCount64();
        }
        return 0;
    default:
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

} // namespace

ULONGLONG closed_at() noexcept {
    return g_closed_at;
}

/// Everything the menu lists: the shortcuts of the Start-menu folders and the Store apps known now.
std::vector<tb::Program> programs_now(HWND bar) {
    std::vector<tb::Program> own, shared;
    // of two programs with one name the first is kept: ours come before Windows' "Task Manager" and "Settings"
    collect(known(FOLDERID_CommonPrograms) / L"WinCpp", own);
    collect(known(FOLDERID_Programs), own);
    collect(known(FOLDERID_CommonPrograms), shared);
    std::vector<tb::Program> apps = store_apps(bar);
    shared.insert(shared.end(), std::make_move_iterator(apps.begin()), std::make_move_iterator(apps.end()));
    return tb::arrange_programs(std::move(own), std::move(shared));
}

UINT apps_message() noexcept {
    static const UINT message = RegisterWindowMessageW(L"WinCppStartApps");
    return message;
}

void warm(HWND bar) {
    (void)store_apps(bar);
}

void apps_came() {
    if (g.main == nullptr) {
        if (g_kept.empty()) {
            // before the first opening: the pictures it will show, so that it need not wait for them
            const std::vector<tb::Program> programs = programs_now(nullptr);
            std::vector<std::size_t> first = tb::find_programs(programs, {});
            (void)tb::under_headings(programs, first);
            for (std::size_t i = 0; i < first.size() && i < 16; ++i) {
                (void)kept_icon(programs[first[i]].path, fluent());
            }
            load_history();
            for (const std::size_t one : tb::recent_programs(programs, g.history, fluent() ? kGridColumns * kGridRows : 0)) {
                (void)kept_icon(programs[one].path, true);
            }
        }
        return; // the next opening lists them
    }
    std::vector<tb::Program> programs = programs_now(nullptr);
    if (programs == g.programs) {
        return;
    }
    const std::vector<tb::Program> before = std::exchange(g.programs, std::move(programs));
    const std::wstring chosen = g.selected < g.shown.size() ? before[g.shown[g.selected]].path : std::wstring();
    lay_out();
    const auto still = std::find_if(g.shown.begin(), g.shown.end(), [&chosen](std::size_t one) { return g.programs[one].path == chosen; });
    g.selected = still != g.shown.end() ? static_cast<std::size_t>(still - g.shown.begin()) : 0; // the same program, wherever it stands now
    if (g.grid_focus && *g.grid_focus >= g.recent.size()) {
        g.grid_focus.reset();
    }
    g.in_list = g.in_list && !g.recent.empty();
    redraw();
}

void toggle(HWND bar) {
    if (g.main != nullptr) {
        DestroyWindow(g.main);
        return;
    }
    g.programs = programs_now(bar);
    load_history();

    RECT bar_rect{};
    GetWindowRect(bar, &bar_rect);
    MONITORINFO screen = {sizeof(screen)};
    GetMonitorInfoW(MonitorFromWindow(bar, MONITOR_DEFAULTTONEAREST), &screen);
    const bool wide = fluent();
    const int wanted_width = wide ? kWideWidth : kWidth, wanted_height = wide ? kWideHeight : kHeight;
    // Windows 11's menu stands over the middle of the bar, where its start button is
    const tb::Box at = tb::menu_place({bar_rect.left, bar_rect.top, bar_rect.right, bar_rect.bottom},
        {screen.rcMonitor.left, screen.rcMonitor.top, screen.rcMonitor.right, screen.rcMonitor.bottom}, px(wanted_width), px(wanted_height),
        wide ? std::optional<long>((bar_rect.left + bar_rect.right) / 2) : std::nullopt);
    g.gpu = gpu::asked_for() && gpu::see_through_works(); // such a window is made as one, or not, from the start
    const HWND made = window(kClass, t(Text::tb_start_title), wanted_width, wanted_height, proc, WS_POPUP | (wide || g.gpu ? 0U : WS_BORDER),
        WS_EX_TOOLWINDOW | WS_EX_TOPMOST | (g.gpu ? WS_EX_NOREDIRECTIONBITMAP : 0U));
    if (made == nullptr) {
        return;
    }
    round_window(made, wide);
    hook_theme(made); // the menus that open from the foot are drawn in the style
    paints_itself(made);
    g.pad = px(wide ? kWidePad : kPad);
    g.row = px(wide ? 40 : kRow);
    g.strong = make_font(font_face(current_style()), 10, FW_SEMIBOLD);
    g.plain = make_font(font_face(current_style()), 9);
    wchar_t name[257] = {};
    DWORD length = static_cast<DWORD>(std::size(name));
    g.user = GetUserNameW(name, &length) ? name : L"";
    g.box = {};
    g.box_scroll = 0;
    g.caret = true;
    g.main = made;
    const int width = at.right - at.left, height = at.bottom - at.top;
    SetWindowPos(made, HWND_TOPMOST, at.left, at.top, width, height, SWP_NOACTIVATE);
    show_matches();

    // glass as the bar has it: the menu is part of the taskbar
    const Look look = current_look();
    const bool glass = glass_on(look, current_style());
    g.glass = false;
    g.ground.reset();
    if (glass && g.gpu) {
        // our own: the screen where the menu is about to stand, through the shader. Once: the menu is gone before
        // what is behind it changes much.
        const int margin = px(24);
        const RECT area{at.left - margin, at.top - margin, at.right + margin, at.bottom + margin};
        const std::vector<std::uint8_t> behind = copy_behind(made, area);
        if (!behind.empty()) {
            gpu::Glass sheet;
            sheet.tint = palette().bg;
            sheet.tint_part = static_cast<float>(std::max(look.tint, 70)) / 100.0F; // thicker than the bar's: words must stay readable over busy windows
            sheet.corner = static_cast<float>(px(wide ? 8 : 0));
            sheet.bezel = static_cast<float>(px(14));
            sheet.bend = static_cast<float>(px(10));
            sheet.rim = 0.25F;
            g.ground = gpu::glass(behind.data(), area.right - area.left, area.bottom - area.top, margin, sheet);
        }
    } else if (glass) {
        g.glass = blur_behind(made, true, palette().bg, look.tint);
    }
    if (wide) { // the two pictures at the foot say what they are when the pointer rests on them
        if (const HWND tips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, 0, 0, 0, 0, made, nullptr, GetModuleHandleW(nullptr), nullptr)) {
            const Parts where = parts();
            g.tip_settings = t(Text::tb_start_settings);
            g.tip_power = t(Text::tb_start_power);
            TOOLINFOW tool = {};
            tool.cbSize = sizeof(tool);
            tool.uFlags = TTF_SUBCLASS;
            tool.hwnd = made;
            tool.uId = 1;
            tool.rect = where.settings;
            tool.lpszText = g.tip_settings.data();
            SendMessageW(tips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
            tool.uId = 2;
            tool.rect = where.power;
            tool.lpszText = g.tip_power.data();
            SendMessageW(tips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
        }
    }
    const UINT blink = GetCaretBlinkTime();
    SetTimer(made, kCaret, blink == INFINITE || blink == 0 ? 60000U : std::max<UINT>(blink, 200), nullptr);
    ShowWindow(made, SW_SHOW);
    SetForegroundWindow(made);
    SetFocus(made);
}

} // namespace wincpp::taskbar::start
