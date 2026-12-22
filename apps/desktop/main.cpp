// wincpp-desktop: the files of the desktop folders as icons over the wallpaper.
//
// Without options it is a preview in an ordinary window. With --desktop the same picture covers the Windows
// desktop on every screen, as windows that stay under all others: Explorer still runs beneath them and shows again
// the moment this program ends (wincpp-shell is what ends Explorer, not this program). No Windows setting is
// changed in either mode. Opening, deleting, pasting and dropping act on the real desktop folders in both.
//
// Icons stand on the main screen until they are carried elsewhere, to another cell or another screen. Where they
// were put is remembered in %LOCALAPPDATA%\WinCpp\desktop-places.txt, for each arrangement of screens by itself
// (the preview window is one of its own).

#include <algorithm>
#include <map>
#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

// Winsock declarations must precede windows.h before including iphlpapi.h.
#include <winsock2.h>
#include <ws2tcpip.h>

#include <windows.h>

#include <windowsx.h>
#include <iphlpapi.h>

#include <commctrl.h>
#include <commoncontrols.h>
#include <shellapi.h>
#include <shlobj.h>

#include <wil/com.h>
#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/livewall.h>
#include <wincpp/shellmarks.h>
#include <wincpp/text.h>
#include <wincpp/ui/gpu.h>
#include <wincpp/ui/ui.h>

#include "deskcore.h"
#include "filecore.h"
#include "fileops.h"
#include "image.h"
#include "video.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace dk = wincpp::desktop;
namespace ops = wincpp::files::ops;

namespace {

constexpr const wchar_t* kClass = shellmarks::kDesktopClass;
constexpr wchar_t kSideClass[] = L"WinCppDesktopSide"; // the windows of the other screens
constexpr wchar_t kMenuClass[] = L"WinCppMacMenuBar";
constexpr UINT_PTR kMenuClock = 20;
constexpr UINT kChanged = WM_APP + 1; // the shell: something in a desktop folder changed
constexpr UINT kLoaded = WM_APP + 2;  // the reader thread: the icons are read (lParam: a Loaded to take over)
constexpr UINT kFrame = WM_APP + 3;   // the video wallpaper: a new picture waits
constexpr UINT kCardLost = WM_APP + 4; // the graphics device is gone: everything on it is made again
constexpr UINT_PTR kReload = 1, kFit = 2, kVideoWatch = 3, kRest = 4;
constexpr int kMargin = 10;

/// One window: the preview, or one screen of the covered desktop. The first is the main screen's.
struct Surface {
    HWND window = nullptr;
    wil::unique_hbitmap fitted; // the wallpaper at the window's size
    SIZE fitted_size{};
    bool tracking = false;
    wil::unique_hfont font; // the names under the icons, at this screen's scale
    UINT font_dpi = 0;
    std::unique_ptr<gpu::Canvas> canvas; // the window is drawn by the graphics card; nothing: by GDI
    gpu::Picture wall;                   // `fitted` on the card
};
std::vector<Surface> g_surfaces;
std::vector<HWND> g_menu_bars;

struct {
    HWND main = nullptr;          // the first surface's window: it owns the timers and the folder watch
    bool whole = false;           // --desktop: covers the screens and stays at the bottom
    std::wstring own, shared;     // the two desktop folders
    std::vector<dk::Icon> icons;
    std::vector<int> pictures;    // per icon: its place in the system's icon list
    std::vector<dk::Place> where; // per icon: the screen and cell it stands on
    dk::Layouts layouts;          // where the user put icons, per arrangement of screens
    dk::View view;                // icon size, order, and whether icons show at all
    wil::com_ptr<IImageList> system_icons;
    int link_picture = -1;        // the small arrow of shortcuts, in the system's icon list
    int selected = -1, hover = -1;
    photo::Image wallpaper;       // as decoded; empty: a plain colour. Held only while windows are fitted (wall_read)
    bool wall_read = false;       // `wallpaper` is what Windows' setting says now
    livewall::Choice live;        // the video wallpaper that is chosen; no file: the picture above
    std::unique_ptr<dk::Video> video;
    bool card = false;                      // video playback or WINCPP_GPU explicitly opts into the card
    bool gpu = false;                       // every window has a canvas
    std::map<int, gpu::Picture> icon_cards; // the system's icons on the card, by their place in its list
    HANDLE frame_handle = nullptr;          // the video's texture that `frame` shows
    gpu::Shared frame;                      // the video's newest frame: the decoder's texture, opened here
    gpu::Picture frame_memory;              // or a copy of it, where the texture cannot be shared
    SIZE frame_size{};
    ULONG watch = 0;
    int pressed = -1;             // the icon the left button went down on, while it may still become a drag
    POINT pressed_at{};
    bool moving = false;          // the pressed icon is being carried to another cell
    std::optional<dk::Place> move_to;
    int last_click = -1;
    DWORD last_click_time = 0;
} g;

std::wstring known_folder(REFKNOWNFOLDERID id) {
    wil::unique_cotaskmem_string path;
    return SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &path)) ? std::wstring(path.get()) : std::wstring();
}

std::vector<dk::Icon> read_folder(const std::wstring& folder) {
    std::vector<dk::Icon> out;
    if (folder.empty()) {
        return out;
    }
    WIN32_FIND_DATAW found{};
    const wil::unique_hfind find(FindFirstFileExW(files::join(folder, L"*").c_str(), FindExInfoBasic, &found, FindExSearchNameMatch, nullptr, 0));
    if (!find) {
        return out;
    }
    do {
        const std::wstring_view name = found.cFileName;
        // desktop.ini and the like: hidden files do not show, as on the Windows desktop by default
        if (name == L"." || name == L".." || (found.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0) {
            continue;
        }
        const bool is_folder = (found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        out.push_back({files::join(folder, name), dk::label_of(name), is_folder ? 0 : (static_cast<std::uint64_t>(found.nFileSizeHigh) << 32) | found.nFileSizeLow,
            (static_cast<std::uint64_t>(found.ftLastWriteTime.dwHighDateTime) << 32) | found.ftLastWriteTime.dwLowDateTime, is_folder});
    } while (FindNextFileW(find.get(), &found));
    return out;
}

/// The number of the window's screen: 0 for the main one, and for a window that is none of ours.
int screen_of(HWND window) {
    for (std::size_t i = 0; i < g_surfaces.size(); ++i) {
        if (g_surfaces[i].window == window) {
            return static_cast<int>(i);
        }
    }
    return 0;
}

bool ours(HWND window) {
    return std::any_of(g_surfaces.begin(), g_surfaces.end(), [window](const Surface& surface) { return surface.window == window; });
}

/// A size at the scale of the screen the window is on: screens of one PC differ, and px() knows the main one's only.
int sx(HWND window, int v) {
    const UINT dpi = GetDpiForWindow(window);
    return MulDiv(v, static_cast<int>(dpi != 0 ? dpi : GetDpiForSystem()), 96);
}

dk::Grid grid_of(HWND window) {
    const SIZE c = client(window);
    const dk::Measures m = dk::measures(g.view.size);
    // macOS desktop icons have a little more breathing room than the compact Windows grid.
    const bool mac = is_macos(current_style());
    return dk::grid(c.cx, c.cy, sx(window, m.cell_w + (mac ? 12 : 0)), sx(window, m.cell_h + (mac ? 10 : 0)),
        sx(window, mac ? 16 : kMargin));
}

/// The style's font at the window's scale.
void fit_font(Surface& surface) {
    const UINT dpi = GetDpiForWindow(surface.window);
    if (dpi == 0 || (surface.font && surface.font_dpi == dpi)) {
        return;
    }
    LOGFONTW look{};
    if (GetObjectW(ui_font(), sizeof(look), &look) == 0) {
        return;
    }
    look.lfHeight = MulDiv(look.lfHeight, static_cast<int>(dpi), static_cast<int>(GetDpiForSystem()));
    look.lfWidth = 0;
    surface.font.reset(CreateFontIndirectW(&look));
    surface.font_dpi = dpi;
}

std::vector<dk::Grid> grids_now() {
    std::vector<dk::Grid> grids;
    for (const Surface& surface : g_surfaces) {
        grids.push_back(grid_of(surface.window));
    }
    return grids;
}

void redraw() {
    for (const Surface& surface : g_surfaces) {
        InvalidateRect(surface.window, nullptr, FALSE);
    }
}

/// WINCPP_DESKTOP_PLACES: another file, for trying an arrangement without touching the user's own.
std::filesystem::path places_file() {
    wchar_t trial[MAX_PATH] = {};
    const DWORD given = GetEnvironmentVariableW(L"WINCPP_DESKTOP_PLACES", trial, MAX_PATH);
    if (given > 0 && given < MAX_PATH) {
        return trial;
    }
    wil::unique_cotaskmem_string local;
    return SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)) ? std::filesystem::path(local.get()) / L"WinCpp" / L"desktop-places.txt" : std::filesystem::path();
}

void load_places() {
    g.layouts.clear();
    const std::filesystem::path file = places_file();
    if (file.empty()) {
        return;
    }
    if (const auto bytes = read_file(file); bytes && bytes.value()) {
        if (auto layouts = dk::parse_places(*bytes.value())) { // a file of another version: the icons stand in order
            g.layouts = std::move(*layouts);
        }
    }
}

void save_places() {
    const std::filesystem::path file = places_file();
    if (file.empty()) {
        return;
    }
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    if (const auto r = write_file_atomic(file, dk::format_places(g.layouts)); !r) {
        info(g.main, r.error().message);
    }
}

/// The view is kept beside the places, and tried out beside a trial's places.
std::filesystem::path view_file() {
    std::filesystem::path file = places_file();
    return file.empty() ? file : file.replace_filename(L"desktop-view.txt");
}

void load_view() {
    g.view = {};
    const std::filesystem::path file = view_file();
    if (file.empty()) {
        return;
    }
    if (const auto bytes = read_file(file); bytes && bytes.value()) {
        g.view = dk::parse_view(*bytes.value()).value_or(dk::View()); // a file of another version: the view as it starts
    }
}

void save_view() {
    const std::filesystem::path file = view_file();
    if (file.empty()) {
        return;
    }
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    if (const auto r = write_file_atomic(file, dk::format_view(g.view)); !r) {
        info(g.main, r.error().message);
    }
}

/// The system's icons at the size the view asks for: the big list for large icons, which would be coarse from 48 dots.
void use_icons() {
    g.icon_cards.clear();
    g.system_icons.reset();
    g.link_picture = -1;
    SHGetImageList(g.view.size == dk::IconSize::big ? SHIL_JUMBO : SHIL_EXTRALARGE, IID_PPV_ARGS(&g.system_icons));
    if (const int overlay = SHGetIconOverlayIndexW(nullptr, IDO_SHGIOI_LINK); overlay > 0 && g.system_icons) {
        int picture = -1;
        if (SUCCEEDED(g.system_icons->GetOverlayImage(overlay, &picture))) {
            g.link_picture = picture;
        }
    }
}

void arrange() {
    if (!g.view.icons) {
        g.where.clear(); // no icon stands anywhere: none is drawn, pointed at or reached by a key
        return;
    }
    const std::vector<dk::Grid> grids = grids_now();
    const auto remembered = g.layouts.find(dk::layout_key(grids));
    g.where = dk::arrange(g.icons, remembered != g.layouts.end() ? remembered->second : dk::Places(), grids);
}

/// What the reader thread hands over.
struct Loaded {
    std::vector<dk::Icon> icons;
    std::vector<int> pictures;
};
unsigned g_reading = 0; // the number of the latest read asked for: an older one that comes in late is dropped

/// The folders are read and the icons looked up away from the window: a desktop folder on a network that does
/// not answer, or a shortcut to a drive that sleeps, must not freeze the desktop.
void reload() {
    const unsigned number = ++g_reading;
    std::thread([number, own = g.own, shared = g.shared, to = g.main, order = g.view.sort] {
        const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)); // icon lookups of shortcuts need it
        auto loaded = std::make_unique<Loaded>();
        loaded->icons = dk::merge(read_folder(own), read_folder(shared));
        dk::sort(loaded->icons, order);
        for (const dk::Icon& icon : loaded->icons) {
            SHFILEINFOW info{};
            SHGetFileInfoW(icon.path.c_str(), 0, &info, sizeof(info), SHGFI_SYSICONINDEX);
            loaded->pictures.push_back(info.iIcon);
        }
        if (com) {
            CoUninitialize();
        }
        if (PostMessageW(to, kLoaded, number, reinterpret_cast<LPARAM>(loaded.get()))) {
            (void)loaded.release(); // the window owns it now
        }
    }).detach();
}

void show_loaded(Loaded&& loaded) {
    const std::wstring kept = g.selected >= 0 && static_cast<std::size_t>(g.selected) < g.icons.size() ? g.icons[static_cast<std::size_t>(g.selected)].path : std::wstring();
    g.icons = std::move(loaded.icons);
    g.pictures = std::move(loaded.pictures);
    g.selected = g.hover = g.pressed = g.last_click = -1;
    for (std::size_t i = 0; i < g.icons.size(); ++i) {
        if (!kept.empty() && g.icons[i].path == kept) {
            g.selected = static_cast<int>(i);
        }
    }
    g.moving = false;
    g.move_to.reset();
    arrange();
    redraw();
}

/// The place under a point of one of our windows; nothing for the margins.
std::optional<dk::Place> place_at(HWND window, POINT at) {
    const auto cell = dk::cell_at(grid_of(window), at.x, at.y);
    return cell ? std::optional<dk::Place>(dk::Place{screen_of(window), *cell}) : std::nullopt;
}

int icon_at(HWND window, POINT at) {
    const auto place = place_at(window, at);
    return place ? dk::icon_on(g.where, *place) : -1;
}

void load_wallpaper() {
    g.wallpaper = {};
    g.wall_read = true;
    wchar_t path[MAX_PATH] = {};
    // WINCPP_DESKTOP_WALLPAPER: another picture for a trial, without touching the Windows setting
    const DWORD trial = GetEnvironmentVariableW(L"WINCPP_DESKTOP_WALLPAPER", path, MAX_PATH);
    if ((trial > 0 && trial < MAX_PATH) || (SystemParametersInfoW(SPI_GETDESKWALLPAPER, MAX_PATH, path, 0) && path[0] != 0)) {
        if (auto picture = photo::decode(path, {0, 0, 0})) {
            g.wallpaper = std::move(picture.value());
        }
    }
}

/// The wallpaper at a window's size, "filled". Nothing without a picture: the desktop's plain colour is painted.
wil::unique_hbitmap fitted_for(SIZE c) {
    if (!g.wall_read) {
        load_wallpaper(); // it was let go after the last fitting
    }
    const dk::Cover cover = dk::cover(g.wallpaper.w, g.wallpaper.h, c.cx, c.cy);
    if (cover.w <= 0) {
        return {};
    }
    const auto pixels = photo::scaled(g.wallpaper, cover.w, cover.h);
    if (!pixels || pixels->size() < static_cast<std::size_t>(cover.w) * static_cast<std::size_t>(cover.h) * 4) {
        return {};
    }
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = c.cx;
    info.bmiHeader.biHeight = -c.cy; // top-down
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    wil::unique_hbitmap bitmap(CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0));
    if (!bitmap || bits == nullptr) {
        return {};
    }
    const std::size_t row = static_cast<std::size_t>(c.cx) * 4;
    for (int y = 0; y < c.cy; ++y) {
        const std::size_t from = (static_cast<std::size_t>(y + cover.y) * static_cast<std::size_t>(cover.w) + static_cast<std::size_t>(cover.x)) * 4;
        std::copy_n(pixels->data() + from, row, static_cast<std::uint8_t*>(bits) + static_cast<std::size_t>(y) * row);
    }
    return bitmap;
}

/// An empty picture of that size to draw into.
wil::unique_hbitmap blank(SIZE c) {
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = c.cx;
    info.bmiHeader.biHeight = -c.cy;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    return wil::unique_hbitmap(c.cx > 0 && c.cy > 0 ? CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr);
}

/// The video's newest frame becomes every window's wallpaper: filling it, or whole with black bars.
void show_frame() {
    if (!g.video) {
        return;
    }
    g.video->frame([](const std::uint8_t* pixels, int w, int h) {
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = w;
        info.bmiHeader.biHeight = -h;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        for (Surface& surface : g_surfaces) {
            const SIZE c = client(surface.window);
            if (c.cx <= 0 || c.cy <= 0 || IsIconic(surface.window)) {
                continue;
            }
            if (!surface.fitted || surface.fitted_size.cx != c.cx || surface.fitted_size.cy != c.cy) {
                surface.fitted = blank(c);
                surface.fitted_size = c;
            }
            if (!surface.fitted) {
                continue;
            }
            const wil::unique_hdc memory(CreateCompatibleDC(nullptr));
            const auto before = wil::SelectObject(memory.get(), surface.fitted.get());
            SetStretchBltMode(memory.get(), COLORONCOLOR);
            if (g.live.fit) {
                const livewall::Box to = livewall::fit_inside(w, h, c.cx, c.cy);
                const RECT all{0, 0, c.cx, c.cy};
                FillRect(memory.get(), &all, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
                StretchDIBits(memory.get(), to.x, to.y, to.w, to.h, 0, 0, w, h, pixels, &info, DIB_RGB_COLORS, SRCCOPY);
            } else {
                const livewall::Box from = livewall::fill_crop(w, h, c.cx, c.cy);
                StretchDIBits(memory.get(), 0, 0, c.cx, c.cy, from.x, from.y, from.w, from.h, pixels, &info, DIB_RGB_COLORS, SRCCOPY);
            }
            InvalidateRect(surface.window, nullptr, FALSE);
        }
    });
}

void fit(Surface& surface) {
    fit_font(surface);
    if (g.video && !g.video->failed()) {
        if (!g.gpu) {
            show_frame(); // the last frame at the new size; the picture of Windows stays out of it
        }
        InvalidateRect(surface.window, nullptr, FALSE);
        return;
    }
    surface.fitted_size = client(surface.window);
    surface.fitted = fitted_for(surface.fitted_size);
    surface.wall.reset();
    DIBSECTION section{};
    if (g.gpu && surface.fitted && GetObjectW(surface.fitted.get(), sizeof(section), &section) == sizeof(section) && section.dsBm.bmBits != nullptr) {
        surface.wall = gpu::from_pixels(static_cast<const std::uint8_t*>(section.dsBm.bmBits), section.dsBm.bmWidth, section.dsBm.bmHeight, true);
        if (surface.wall) {
            surface.fitted.reset(); // the card has it: a second copy in memory is a screen's worth of megabytes for nothing
        }
    }
    InvalidateRect(surface.window, nullptr, FALSE);
}

/// The decoded wallpaper is as large as the picture's file says, often larger than a screen: once the windows have
/// their own pictures of it, it is let go and read again when a window needs another size.
void rest_wallpaper() {
    g.wallpaper = {};
    g.wall_read = false;
}

void fit_one(Surface& surface) {
    fit(surface);
    rest_wallpaper();
}

void fit_wallpaper() {
    for (Surface& surface : g_surfaces) {
        fit(surface);
    }
    rest_wallpaper();
}

/// A window that hides the whole desktop of its screen, a maximized one or a game: nobody sees the video then.
bool desktop_hidden() {
    const HWND front = GetForegroundWindow();
    if (front == nullptr || ours(front) || IsIconic(front) || !IsWindowVisible(front)) {
        return false;
    }
    wchar_t kind[64] = {};
    GetClassNameW(front, kind, 64);
    if (std::wstring_view(kind) == L"Progman" || std::wstring_view(kind) == L"WorkerW" || std::wstring_view(kind) == L"Shell_TrayWnd") {
        return false; // the desktop and the taskbar of Windows hide nothing of ours
    }
    RECT r{};
    MONITORINFO screen = {sizeof(screen)};
    if (!GetWindowRect(front, &r) || !GetMonitorInfoW(MonitorFromWindow(front, MONITOR_DEFAULTTONEAREST), &screen)) {
        return false;
    }
    const RECT& area = screen.rcWork;
    return livewall::covers({r.left, r.top, r.right - r.left, r.bottom - r.top}, {area.left, area.top, area.right - area.left, area.bottom - area.top});
}

void forget_frame();
void make_canvases();

/// Reads which video is chosen and starts, changes or ends the playing. Called at the start and whenever a
/// setting changed.
void apply_video() {
    livewall::Choice wanted;
    if (const auto config = load_config(config_path())) {
        wanted = livewall::read(config.value());
    }
    wchar_t trial[MAX_PATH] = {}; // WINCPP_DESKTOP_VIDEO: another video for a trial, without touching the settings
    if (const DWORD n = GetEnvironmentVariableW(L"WINCPP_DESKTOP_VIDEO", trial, MAX_PATH); n > 0 && n < MAX_PATH) {
        wanted.video = trial;
    }
    std::error_code ec;
    if (!wanted.video.empty() && !std::filesystem::is_regular_file(wanted.video, ec)) {
        wanted.video.clear(); // the file is gone: the picture of Windows shows
    }
    if (wanted == g.live && (g.video != nullptr) == !wanted.video.empty()) {
        return;
    }
    const bool same_playing = g.video && wanted.video == g.live.video && wanted.speed == g.live.speed;
    g.live = wanted;
    if (same_playing) {
        if (!g.gpu) {
            show_frame(); // only how it is shown changed
        }
        redraw();
        return;
    }
    g.video.reset();
    forget_frame();
    KillTimer(g.main, kVideoWatch);
    if (g.live.video.empty()) {
        fit_wallpaper();
        return;
    }
    SIZE largest{};
    for (const Surface& surface : g_surfaces) {
        const SIZE c = client(surface.window);
        if (static_cast<std::int64_t>(c.cx) * c.cy > static_cast<std::int64_t>(largest.cx) * largest.cy) {
            largest = c;
        }
    }
    if (!g.card) {
        g.card = true; // video frames go from the decoder to the screen without leaving the card
        make_canvases();
    }
    g.video = std::make_unique<dk::Video>(g.live.video, g.live.speed, largest.cx, largest.cy, g.main, kFrame);
    if (!g.gpu) {
        g.video->memory_only(); // GDI draws from memory
    }
    SetTimer(g.main, kVideoWatch, 1000, nullptr);
}

/// Once a second while a video plays: it rests when nobody can see it, and gives way to the picture when the
/// file cannot be played.
void watch_video() {
    if (!g.video) {
        return;
    }
    if (g.video->failed()) {
        g.video.reset();
        forget_frame();
        fit_wallpaper();
        return;
    }
    g.video->pause(g.live.pause && desktop_hidden());
    SetTimer(g.main, kVideoWatch, 1000, nullptr);
}

/// A veil of white over `r`: the wallpaper shows through, lighter. `strength` of 255.
void veil(HDC dc, const RECT& r, BYTE strength, COLORREF colour = RGB(255, 255, 255)) {
    const wil::unique_hdc memory(CreateCompatibleDC(dc));
    const wil::unique_hbitmap dot(CreateCompatibleBitmap(dc, 1, 1));
    const auto before = wil::SelectObject(memory.get(), dot.get());
    SetPixel(memory.get(), 0, 0, colour);
    const BLENDFUNCTION blend = {AC_SRC_OVER, 0, strength, 0};
    AlphaBlend(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, memory.get(), 0, 0, 1, 1, blend);
}

void paint(HWND window, HDC dc, const RECT& r) {
    const int screen = screen_of(window);
    const Surface* surface = ours(window) ? &g_surfaces[static_cast<std::size_t>(screen)] : nullptr;
    if (surface != nullptr && surface->fitted && surface->fitted_size.cx > 0 && surface->fitted_size.cy > 0) {
        const wil::unique_hdc memory(CreateCompatibleDC(dc));
        const auto before = wil::SelectObject(memory.get(), surface->fitted.get());
        // while the window is being resized the picture is of the size before: stretched for those moments
        StretchBlt(dc, 0, 0, r.right, r.bottom, memory.get(), 0, 0, surface->fitted_size.cx, surface->fitted_size.cy, SRCCOPY);
    } else {
        fill(dc, r, GetSysColor(COLOR_BACKGROUND));
    }
    const dk::Grid grid = grid_of(window);
    if (g.moving && g.move_to && g.move_to->screen == screen) { // where the carried icon would land
        const dk::Spot spot = dk::spot_of(grid, g.move_to->cell);
        veil(dc, {spot.x + sx(window, 2), spot.y + sx(window, 2), spot.x + grid.cell_w - sx(window, 2), spot.y + grid.cell_h - sx(window, 2)}, 50);
    }
    const auto font = wil::SelectObject(dc, surface != nullptr && surface->font ? surface->font.get() : ui_font());
    SetBkMode(dc, TRANSPARENT);
    const int icon = sx(window, dk::measures(g.view.size).icon);
    for (std::size_t i = 0; i < g.icons.size() && i < g.where.size(); ++i) {
        if (g.where[i].screen != screen) {
            continue;
        }
        const dk::Spot spot = dk::spot_of(grid, g.where[i].cell);
        if (spot.x >= r.right) {
            continue; // more icons than the screen holds
        }
        const RECT cell{spot.x + sx(window, 2), spot.y + sx(window, 2), spot.x + grid.cell_w - sx(window, 2), spot.y + grid.cell_h - sx(window, 2)};
        if (static_cast<int>(i) == g.selected) {
            veil(dc, cell, 70, is_macos(current_style()) ? palette().accent : RGB(255, 255, 255));
        } else if (static_cast<int>(i) == g.hover) {
            veil(dc, cell, 35);
        }
        if (g.system_icons) {
            IMAGELISTDRAWPARAMS draw = {sizeof(draw)};
            draw.himl = IImageListToHIMAGELIST(g.system_icons.get());
            draw.i = g.pictures[i];
            draw.hdcDst = dc;
            draw.x = spot.x + (grid.cell_w - icon) / 2;
            draw.y = spot.y + sx(window, 8);
            draw.cx = draw.cy = icon;
            draw.rgbBk = draw.rgbFg = CLR_NONE;
            draw.fStyle = ILD_TRANSPARENT | ILD_SCALE;
            g.system_icons->Draw(&draw);
            if (g.link_picture >= 0 && dk::is_shortcut(g.icons[i].path)) {
                // the arrow's own picture fills most of an icon's frame: at half the size, in the lower left corner
                draw.i = g.link_picture;
                draw.cx = draw.cy = icon / 2;
                draw.y += icon - icon / 2;
                g.system_icons->Draw(&draw);
            }
        }
        // two lines of name, white with a dark edge: readable on a light wallpaper and on a dark one
        RECT text{cell.left + sx(window, 2), spot.y + sx(window, 8) + icon + sx(window, 4), cell.right - sx(window, 2), cell.bottom - sx(window, 2)};
        const UINT format = DT_CENTER | DT_WORDBREAK | DT_EDITCONTROL | DT_END_ELLIPSIS | DT_NOPREFIX;
        RECT shadow = text;
        OffsetRect(&shadow, 1, 1);
        const bool mac = is_macos(current_style());
        SetTextColor(dc, mac ? RGB(255, 255, 255) : RGB(0, 0, 0));
        DrawTextW(dc, g.icons[i].label.c_str(), -1, &shadow, format);
        SetTextColor(dc, mac ? palette().text : RGB(255, 255, 255));
        DrawTextW(dc, g.icons[i].label.c_str(), -1, &text, format);
    }
}

// ---- the same picture, drawn by the graphics card ----

gpu::Picture icon_card(int picture) {
    if (const auto found = g.icon_cards.find(picture); found != g.icon_cards.end()) {
        return found->second;
    }
    gpu::Picture made;
    wil::unique_hicon icon;
    if (g.system_icons && SUCCEEDED(g.system_icons->GetIcon(picture, ILD_TRANSPARENT, &icon))) {
        made = gpu::from_icon(icon.get());
    }
    return g.icon_cards.emplace(picture, std::move(made)).first->second;
}

/// The icons and their names: what paint() draws over the wallpaper.
void draw_icons(const Surface& surface, gpu::Canvas& canvas) {
    const HWND window = surface.window;
    const int screen = screen_of(window);
    const SIZE c = canvas.size();
    const dk::Grid grid = grid_of(window);
    const auto cell_of = [&](const dk::Spot& spot) {
        return RECT{spot.x + sx(window, 2), spot.y + sx(window, 2), spot.x + grid.cell_w - sx(window, 2), spot.y + grid.cell_h - sx(window, 2)};
    };
    if (g.moving && g.move_to && g.move_to->screen == screen) { // where the carried icon would land
        canvas.fill(cell_of(dk::spot_of(grid, g.move_to->cell)), RGB(255, 255, 255), 50 / 255.0F);
    }
    gpu::Font font{L"Segoe UI", static_cast<float>(sx(window, 12)), FW_NORMAL};
    LOGFONTW look{};
    if (GetObjectW(surface.font ? surface.font.get() : ui_font(), sizeof(look), &look) != 0 && look.lfHeight != 0) {
        font = {look.lfFaceName, static_cast<float>(look.lfHeight < 0 ? -look.lfHeight : look.lfHeight), static_cast<int>(look.lfWeight)};
    }
    const int icon = sx(window, dk::measures(g.view.size).icon);
    for (std::size_t i = 0; i < g.icons.size() && i < g.where.size() && i < g.pictures.size(); ++i) {
        if (g.where[i].screen != screen) {
            continue;
        }
        const dk::Spot spot = dk::spot_of(grid, g.where[i].cell);
        if (spot.x >= c.cx) {
            continue; // more icons than the screen holds
        }
        const RECT cell = cell_of(spot);
        if (static_cast<int>(i) == g.selected) {
            canvas.fill(cell, is_macos(current_style()) ? palette().accent : RGB(255, 255, 255), is_macos(current_style()) ? 0.24F : 70 / 255.0F);
        } else if (static_cast<int>(i) == g.hover) {
            canvas.fill(cell, RGB(255, 255, 255), 35 / 255.0F);
        }
        const int x = spot.x + (grid.cell_w - icon) / 2, y = spot.y + sx(window, 8);
        canvas.draw(icon_card(g.pictures[i]), {x, y, x + icon, y + icon});
        if (g.link_picture >= 0 && dk::is_shortcut(g.icons[i].path)) {
            canvas.draw(icon_card(g.link_picture), {x, y + icon - icon / 2, x + icon / 2, y + icon});
        }
        // two lines of name, white with a dark edge: readable on a light wallpaper and on a dark one
        const RECT text{cell.left + sx(window, 2), y + icon + sx(window, 4), cell.right - sx(window, 2), cell.bottom - sx(window, 2)};
        RECT shadow = text;
        OffsetRect(&shadow, 1, 1);
        const bool mac = is_macos(current_style());
        canvas.text(g.icons[i].label, shadow, font, mac ? RGB(255, 255, 255) : RGB(0, 0, 0), true);
        canvas.text(g.icons[i].label, text, font, mac ? palette().text : RGB(255, 255, 255), true);
    }
}

void lost_card();

/// One window, by the graphics card. `changed`: the icons are drawn again; otherwise only what is behind them is
/// new (a video frame) and their picture of the last time goes on top.
void render(Surface& surface, bool changed) {
    gpu::Canvas& canvas = *surface.canvas;
    const bool playing = g.video && !g.video->failed();
    const gpu::Picture& frame = g.frame.picture ? g.frame.picture : g.frame_memory;
    const bool locked = playing && g.frame.picture && g.frame.lock;
    if (locked && g.frame.lock->AcquireSync(0, 30) != S_OK) {
        if (changed) {
            InvalidateRect(surface.window, nullptr, FALSE); // the decoder is writing the frame: once more, a moment later
        }
        return;
    }
    const auto unlock = wil::scope_exit([&] {
        if (locked) {
            (void)g.frame.lock->ReleaseSync(0);
        }
    });
    if (!canvas.begin()) {
        return;
    }
    const SIZE c = canvas.size();
    const RECT all{0, 0, c.cx, c.cy};
    if (playing && frame && g.frame_size.cx > 0) {
        if (g.live.fit) {
            const livewall::Box to = livewall::fit_inside(g.frame_size.cx, g.frame_size.cy, c.cx, c.cy);
            canvas.clear(RGB(0, 0, 0));
            canvas.draw(frame, {to.x, to.y, to.x + to.w, to.y + to.h});
        } else {
            const livewall::Box from = livewall::fill_crop(g.frame_size.cx, g.frame_size.cy, c.cx, c.cy);
            const RECT part{from.x, from.y, from.x + from.w, from.y + from.h};
            canvas.draw(frame, all, &part);
        }
    } else if (surface.wall) {
        canvas.draw(surface.wall, all); // while the window is being resized the picture is of the size before
    } else {
        canvas.clear(GetSysColor(COLOR_BACKGROUND));
    }
    if (!changed && canvas.has_layer()) {
        canvas.draw_layer();
    } else if (canvas.begin_layer()) {
        draw_icons(surface, canvas);
        canvas.end_layer();
        canvas.draw_layer();
    } else {
        draw_icons(surface, canvas);
    }
    if (!canvas.end()) {
        PostMessageW(g.main, kCardLost, 0, 0); // not here: this canvas is in use
    }
}

/// A video frame has come: it is opened or copied, and every window shows it.
void show_frame_card() {
    if (!g.video) {
        return;
    }
    int w = 0, h = 0;
    if (const HANDLE handle = g.video->shared(w, h); handle != nullptr) {
        if (handle != g.frame_handle) {
            g.frame = gpu::open_shared(handle);
            g.frame_handle = handle;
            g.frame_memory.reset();
            if (!g.frame.picture) {
                g.video->memory_only(); // this card does not draw the decoder's texture: the frames come through memory
                return;
            }
        }
        g.frame_size = {w, h};
    } else {
        g.frame = {};
        g.frame_handle = nullptr;
        g.video->frame([](const std::uint8_t* pixels, int width, int height) {
            const D2D1_SIZE_U size = g.frame_memory ? g.frame_memory->GetPixelSize() : D2D1_SIZE_U{};
            if (g.frame_memory && size.width == static_cast<UINT32>(width) && size.height == static_cast<UINT32>(height)) {
                (void)g.frame_memory->CopyFromMemory(nullptr, pixels, static_cast<UINT32>(width) * 4);
            } else {
                g.frame_memory = gpu::from_pixels(pixels, width, height, true);
            }
            g.frame_size = {width, height};
        });
    }
    for (Surface& surface : g_surfaces) {
        if (surface.canvas && !IsIconic(surface.window)) {
            render(surface, false);
        }
    }
}

void forget_frame() {
    g.frame = {};
    g.frame_handle = nullptr;
    g.frame_memory.reset();
    g.frame_size = {};
}

/// Gives every window a canvas. All or none: one window by GDI among the others would show another picture.
void make_canvases() {
    g.card = g.card || gpu::asked_for();
    g.gpu = g.card;
    for (Surface& surface : g_surfaces) {
        if (!g.gpu) {
            break;
        }
        if (!surface.canvas) {
            surface.canvas = gpu::Canvas::make(surface.window);
        }
        g.gpu = g.gpu && surface.canvas != nullptr;
    }
    if (!g.gpu) {
        for (Surface& surface : g_surfaces) {
            surface.canvas.reset();
            surface.wall.reset();
        }
    }
}

void drop_card() {
    for (Surface& surface : g_surfaces) {
        surface.canvas.reset();
        surface.wall.reset();
    }
    g.icon_cards.clear();
    forget_frame();
    gpu::forget();
}

/// The graphics device went away (a driver update, the card was switched): everything on it is made again.
void lost_card() {
    if (!g.gpu) {
        return;
    }
    drop_card();
    make_canvases();
    const livewall::Choice playing = g.live;
    if (g.video) { // its frames went to textures of the lost device's time: it starts again
        g.video.reset();
        g.live = {};
    }
    fit_wallpaper();
    if (!playing.video.empty()) {
        apply_video();
    }
}

const std::wstring* path_of(int index) {
    return index >= 0 && static_cast<std::size_t>(index) < g.icons.size() ? &g.icons[static_cast<std::size_t>(index)].path : nullptr;
}

void open_icon(HWND owner, int index) {
    if (const std::wstring* path = path_of(index)) {
        const std::wstring folder = files::parent_of(*path).value_or(std::wstring());
        ShellExecuteW(owner, nullptr, path->c_str(), nullptr, folder.empty() ? nullptr : folder.c_str(), SW_SHOWNORMAL);
    }
}

void select(int index) {
    if (index != g.selected) {
        g.selected = index;
        redraw();
    }
}

void remove_selected(HWND owner, bool permanent) {
    if (const std::wstring* path = path_of(g.selected)) {
        const std::array<std::wstring, 1> paths{*path};
        if (ops::remove(owner, paths, permanent)) {
            reload();
        }
    }
}

/// A WinCpp program that is installed beside this one, or stands next to it in a build folder.
std::filesystem::path our_program(const wchar_t* component, const wchar_t* exe) {
    wchar_t self[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, self, MAX_PATH) == 0) {
        return {};
    }
    const std::filesystem::path here = std::filesystem::path(self).parent_path();
    std::error_code ec;
    for (const std::filesystem::path& candidate : {here.parent_path() / component / exe, here / exe}) {
        if (std::filesystem::exists(candidate, ec)) {
            return candidate;
        }
    }
    return {};
}

/// A page of WinCpp Settings, or Windows' own where that is not installed.
void open_settings(HWND owner, const wchar_t* page) {
    if (const std::filesystem::path settings = our_program(L"settings", L"wincpp-settings.exe"); !settings.empty()) {
        ShellExecuteW(owner, L"open", settings.c_str(), page, nullptr, SW_SHOWNORMAL);
    } else {
        ShellExecuteW(owner, L"open", (std::wstring(L"ms-settings:") + page).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

void open_terminal(HWND owner) {
    const std::wstring there = L"-d \"" + g.own + L"\"";
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(owner, L"open", L"wt.exe", there.c_str(), g.own.c_str(), SW_SHOWNORMAL)) <= 32) {
        ShellExecuteW(owner, L"open", L"cmd.exe", nullptr, g.own.c_str(), SW_SHOWNORMAL); // no Windows Terminal on this PC
    }
}

/// Asks for a name, starting from a free one, and makes the folder or the empty text file on the user's desktop.
/// Whether a wireless network adapter is currently associated with an active interface.
bool wifi_connected() {
    ULONG bytes = 0;
    const ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    DWORD result = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, nullptr, &bytes);
    if (result != ERROR_BUFFER_OVERFLOW || bytes == 0) return false;
    std::vector<BYTE> storage(bytes);
    auto* adapters = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(storage.data());
    result = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, adapters, &bytes);
    if (result != NO_ERROR) return false;
    for (const IP_ADAPTER_ADDRESSES* item = adapters; item != nullptr; item = item->Next) {
        if (item->IfType == IF_TYPE_IEEE80211 && item->OperStatus == IfOperStatusUp) return true;
    }
    return false;
}

void make_new(HWND owner, bool folder);

enum MenuCommand : UINT {
    kMenuOpenDesktop = 1001, kMenuNewFolder, kMenuNewText, kMenuRefresh, kMenuClose,
    kMenuClipboard, kMenuDisplay, kMenuPersonalize, kMenuTaskbar, kMenuHelp,
    kMenuVolumeUp, kMenuVolumeDown, kMenuVolumeMute, kMenuSoundSettings
};

/// A real popup is used for each menu title; the desktop itself remains non-activating.
void show_menu(HWND owner, UINT menu_id, POINT at) {
    HMENU popup = CreatePopupMenu();
    if (popup == nullptr) return;
    const auto destroy = wil::scope_exit([popup] { DestroyMenu(popup); });
    const auto add = [popup](UINT id, const wchar_t* label) { AppendMenuW(popup, MF_STRING, id, label); };
    switch (menu_id) {
    case 0:
        add(kMenuOpenDesktop, L"Open Desktop Folder");
        add(kMenuNewFolder, L"New Folder");
        add(kMenuNewText, L"New Text File");
        AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
        add(kMenuRefresh, L"Refresh");
        AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
        add(kMenuClose, L"Close Desktop");
        break;
    case 1: add(kMenuClipboard, L"Clipboard Settings…"); break;
    case 2:
        add(kMenuDisplay, L"Display Settings…");
        add(kMenuPersonalize, L"Personalization…");
        break;
    case 3: add(kMenuTaskbar, L"Taskbar Settings…"); break;
    case 4: add(kMenuHelp, L"WinCpp on GitHub"); break;
    default: return;
    }
    SetForegroundWindow(owner);
    const UINT command = TrackPopupMenu(popup, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
        at.x, at.y, 0, owner, nullptr);
    switch (command) {
    case kMenuOpenDesktop: ShellExecuteW(owner, L"open", L"explorer.exe", g.own.c_str(), nullptr, SW_SHOWNORMAL); break;
    case kMenuNewFolder: make_new(owner, true); break;
    case kMenuNewText: make_new(owner, false); break;
    case kMenuRefresh: load_wallpaper(); fit_wallpaper(); reload(); break;
    case kMenuClose: DestroyWindow(g.main); break;
    case kMenuClipboard: open_settings(owner, L"clipboard"); break;
    case kMenuDisplay: open_settings(owner, L"display"); break;
    case kMenuPersonalize: open_settings(owner, L"personalization"); break;
    case kMenuTaskbar: open_settings(owner, L"taskbar"); break;
    case kMenuHelp: ShellExecuteW(owner, L"open", L"https://github.com/syedshabir336/WinCpp", nullptr, nullptr, SW_SHOWNORMAL); break;
    default: break;
    }
}

/// Send a media-key press through the normal Windows input path so the system mixer handles it.
void send_volume_key(WORD key) {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = key;
    SendInput(1, &input, sizeof(input));
    input.ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(1, &input, sizeof(input));
}

void show_volume_menu(HWND owner, POINT at) {
    HMENU popup = CreatePopupMenu();
    if (!popup) return;
    const auto destroy = wil::scope_exit([popup] { DestroyMenu(popup); });
    AppendMenuW(popup, MF_STRING, kMenuVolumeUp, L"Volume Up");
    AppendMenuW(popup, MF_STRING, kMenuVolumeDown, L"Volume Down");
    AppendMenuW(popup, MF_STRING, kMenuVolumeMute, L"Mute / Unmute");
    AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(popup, MF_STRING, kMenuSoundSettings, L"Sound Settings…");
    SetForegroundWindow(owner);
    switch (TrackPopupMenu(popup, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, 0, owner, nullptr)) {
    case kMenuVolumeUp: send_volume_key(VK_VOLUME_UP); break;
    case kMenuVolumeDown: send_volume_key(VK_VOLUME_DOWN); break;
    case kMenuVolumeMute: send_volume_key(VK_VOLUME_MUTE); break;
    case kMenuSoundSettings: open_settings(owner, L"sound"); break;
    default: break;
    }
}

/// A topmost, non-activating menu strip; desktop wallpaper windows themselves stay at the bottom.
LRESULT CALLBACK menu_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps{}; HDC dc = BeginPaint(h, &ps); RECT r{}; GetClientRect(h, &r);
        const Palette& p = palette(); HBRUSH bg = CreateSolidBrush(p.bg); FillRect(dc, &r, bg); DeleteObject(bg);
        SetBkMode(dc, TRANSPARENT); SetTextColor(dc, p.text);
        const std::wstring face(font_face(current_style()));
        HFONT font = CreateFontW(-13, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, face.c_str());
        HGDIOBJ old = ::SelectObject(dc, font); RECT left{18,0,120,r.bottom}; DrawTextW(dc,L"●  WinCpp",-1,&left,DT_LEFT|DT_VCENTER|DT_SINGLELINE);
        SetTextColor(dc,p.dim);
        for (const auto& entry : std::array<std::pair<const wchar_t*, int>, 5>{{
            {L"File", 132}, {L"Edit", 174}, {L"View", 214}, {L"Window", 254}, {L"Help", 322}}}) {
            RECT item{entry.second, 0, entry.second + 58, r.bottom};
            DrawTextW(dc, entry.first, -1, &item, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
        SYSTEMTIME now{}; GetLocalTime(&now); wchar_t time[32]{}, date[64]{};
        GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT,TIME_NOSECONDS,&now,nullptr,time,32); GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &now, L"ddd MMM d", date, 64, nullptr);
        SetTextColor(dc,p.text); RECT right{r.right-260,0,r.right-18,r.bottom};
        SYSTEM_POWER_STATUS power{};
        const bool has_battery = GetSystemPowerStatus(&power) && power.BatteryFlag != 255 &&
            (power.BatteryFlag & 128) == 0 && power.BatteryLifePercent <= 100;
        std::wstring status = wifi_connected() ? L"Wi-Fi" : L"◌";
        if (has_battery) {
            status += L"     " + std::to_wstring(power.BatteryLifePercent) + L"%";
            if (power.ACLineStatus == 1) status += L" ⚡";
        }
        status += L"     🔊     " + std::wstring(date) + L"  " + time;
        DrawTextW(dc,status.c_str(),-1,&right,DT_RIGHT|DT_VCENTER|DT_SINGLELINE);
        SelectObject(dc,old); DeleteObject(font); EndPaint(h,&ps); return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_TIMER: InvalidateRect(h,nullptr,FALSE); return 0;
    case WM_LBUTTONUP: {
        const int x = GET_X_LPARAM(lp);
        RECT r{}; GetClientRect(h, &r);
        POINT at{x, r.bottom};
        ClientToScreen(h, &at);
        if (x >= 126 && x < 170) show_menu(h, 0, at);
        else if (x >= 170 && x < 210) show_menu(h, 1, at);
        else if (x >= 210 && x < 250) show_menu(h, 2, at);
        else if (x >= 250 && x < 318) show_menu(h, 3, at);
        else if (x >= 318 && x < 378) show_menu(h, 4, at);
        else if (x >= r.right - 420 && x < r.right - 330) show_volume_menu(h, at);
        else if (x >= r.right - 330 && x < r.right - 260) open_settings(h, L"network");
        return 0;
    }
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_DESTROY: {
        KillTimer(h, kMenuClock);
        g_menu_bars.erase(std::remove(g_menu_bars.begin(), g_menu_bars.end(), h), g_menu_bars.end());
        return 0;
    }
    default: return DefWindowProcW(h,msg,wp,lp);
    }
}

void create_menu_bar() {
    if (!g.whole || !is_macos(current_style())) return;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM) -> BOOL {
        MONITORINFO info{sizeof(info)};
        if (!GetMonitorInfoW(monitor, &info)) return TRUE;
        const RECT& r = info.rcMonitor;
        const UINT dpi = GetDpiForSystem();
        const int height = MulDiv(30, static_cast<int>(dpi), 96);
        HWND bar = window(kMenuClass, L"WinCpp Menu Bar", r.right - r.left, height,
            menu_proc, WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE);
        if (bar == nullptr) return TRUE;
        g_menu_bars.push_back(bar);
        SetWindowPos(bar, HWND_TOPMOST, r.left, r.top, r.right - r.left, height,
            SWP_NOACTIVATE | SWP_SHOWWINDOW);
        SetTimer(bar, kMenuClock, 15000, nullptr);
        return TRUE;
    }, 0);
}

void sync_menu_bar() {
    while (!g_menu_bars.empty()) {
        DestroyWindow(g_menu_bars.back());
    }
    create_menu_bar();
}
void make_new(HWND owner, bool folder) {
    if (g.own.empty()) {
        return;
    }
    const std::wstring wanted = folder ? std::wstring(t(Text::fm_new_folder)) : std::wstring(t(Text::desk_new_text_name)) + L".txt";
    const std::wstring suggested = files::free_name(wanted, [](const std::wstring& name) { return GetFileAttributesW(files::join(g.own, name).c_str()) != INVALID_FILE_ATTRIBUTES; });
    const auto name = prompt(owner, t(folder ? Text::fm_m_new_folder : Text::desk_new_text), suggested);
    if (!name) {
        return;
    }
    if (const auto problem = files::name_problem(*name)) {
        info(owner, t(*problem));
        return;
    }
    if (folder ? ops::new_folder(owner, g.own, *name) : ops::new_file(g.own, *name)) {
        reload();
    }
}

/// A shortcut is renamed by the name under it: its ".lnk" stays.
void rename_icon(HWND owner, int index) {
    const std::wstring* path = path_of(index);
    if (path == nullptr) {
        return;
    }
    const std::wstring file(files::leaf_of(*path)), old_label = g.icons[static_cast<std::size_t>(index)].label;
    const auto typed = prompt(owner, t(Text::fm_m_rename), old_label);
    if (!typed || *typed == old_label) {
        return;
    }
    const std::wstring name = *typed + file.substr(old_label.size() <= file.size() ? old_label.size() : file.size());
    if (const auto problem = files::name_problem(name)) {
        info(owner, t(*problem));
        return;
    }
    if (ops::rename(owner, *path, name)) {
        reload();
    }
}

void copy_path(HWND owner, const std::wstring& path) {
    const std::wstring text = L"\"" + path + L"\"";
    const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    wil::unique_hglobal memory(GlobalAlloc(GMEM_MOVEABLE, bytes));
    if (!memory || !OpenClipboard(owner)) {
        return;
    }
    if (void* to = GlobalLock(memory.get())) {
        memcpy(to, text.c_str(), bytes);
        GlobalUnlock(memory.get());
        EmptyClipboard();
        if (SetClipboardData(CF_UNICODETEXT, memory.get()) != nullptr) {
            (void)memory.release(); // the clipboard owns it now
        }
    }
    CloseClipboard();
}

/// A new icon size or order: the places of the old one say nothing about it, the icons stand in order again.
void change_view(const dk::View& view) {
    const bool size = view.size != g.view.size, order = view.sort != g.view.sort;
    g.view = view;
    save_view();
    if (size) {
        use_icons();
    }
    if (order) {
        if (g.layouts.erase(dk::layout_key(grids_now())) > 0) {
            save_places();
        }
        reload(); // read again in the new order
    }
    g.selected = g.hover = -1;
    arrange();
    redraw();
}

void menu(HWND owner, int index, POINT screen) {
    enum class Do : UINT { none, open, open_with, cut, copy, copy_as_path, rename, remove, properties, more, paste, refresh, line_up, close,
        large_icons, medium_icons, small_icons, show_icons, by_name, by_size, by_type, by_date, new_folder, new_text, display, personalize, terminal };
    using enum Do;
    const auto line = [] { return MenuLine{}; };
    const auto item = [](Text text, Do action, bool ticked = false) { return MenuLine{std::wstring(t(text)), static_cast<UINT>(action), ticked, {}}; };
    std::vector<MenuLine> items;
    const std::string layout = dk::layout_key(grids_now());
    const std::wstring* path = path_of(index);
    if (path != nullptr) {
        items.push_back(item(Text::fm_m_open, open));
        if ((GetFileAttributesW(path->c_str()) & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            items.push_back(item(Text::fm_m_open_with, open_with));
        }
        items.insert(items.end(), {line(), item(Text::fm_m_cut, cut), item(Text::fm_m_copy, copy), item(Text::fm_m_copy_path, copy_as_path), line(),
            item(Text::fm_m_rename, rename), item(Text::fm_m_delete, remove), line(), item(Text::fm_m_properties, properties), line(), item(Text::fm_m_more, more)});
    } else {
        const dk::View& v = g.view;
        items.push_back({std::wstring(t(Text::fm_m_view)), 0, false, {item(Text::desk_large, large_icons, v.size == dk::IconSize::big),
            item(Text::desk_medium, medium_icons, v.size == dk::IconSize::medium), item(Text::desk_small, small_icons, v.size == dk::IconSize::little), line(),
            item(Text::desk_show_icons, show_icons, v.icons)}});
        items.push_back({std::wstring(t(Text::desk_sort)), 0, false, {item(Text::fm_col_name, by_name, v.sort == dk::Sort::name), item(Text::fm_col_size, by_size, v.sort == dk::Sort::size),
            item(Text::fm_col_type, by_type, v.sort == dk::Sort::type), item(Text::fm_col_date, by_date, v.sort == dk::Sort::date)}});
        items.push_back(item(Text::fm_m_refresh, refresh));
        if (g.layouts.contains(layout)) {
            items.push_back(item(Text::desk_line_up, line_up));
        }
        items.push_back(line());
        if (!g.own.empty()) {
            if (ops::can_paste()) {
                items.push_back(item(Text::fm_m_paste, paste));
            }
            items.push_back({std::wstring(t(Text::desk_new)), 0, false, {item(Text::fm_new_folder, new_folder), item(Text::desk_new_text, new_text)}});
            items.push_back(line());
        }
        items.insert(items.end(), {item(Text::desk_display, display), item(Text::desk_personalize, personalize)});
        if (!g.own.empty()) {
            items.insert(items.end(), {item(Text::desk_terminal, terminal), line(), item(Text::fm_m_more, more)});
        }
        items.insert(items.end(), {line(), item(g.whole ? Text::desk_close_whole : Text::desk_close, close)});
    }
    dk::View view = g.view;
    const Do picked = static_cast<Do>(choose(owner, items, screen.x, screen.y));
    switch (picked) {
    case Do::open:
        open_icon(owner, index);
        break;
    case open_with:
        if (path != nullptr) {
            ops::open_with(owner, *path);
        }
        break;
    case cut:
    case copy:
        if (path != nullptr) {
            const std::array<std::wstring, 1> paths{*path};
            ops::to_clipboard(paths, picked == cut);
        }
        break;
    case copy_as_path:
        if (path != nullptr) {
            copy_path(owner, *path);
        }
        break;
    case rename:
        rename_icon(owner, index);
        break;
    case remove:
        remove_selected(owner, false);
        break;
    case properties:
        if (path != nullptr) {
            ops::properties(owner, *path);
        }
        break;
    case more:
        if (path != nullptr) {
            const std::array<std::wstring, 1> paths{*path};
            ops::shell_menu(owner, paths, screen);
        } else {
            ops::folder_menu(owner, g.own, screen);
        }
        reload(); // whatever was picked may have changed the folder
        break;
    case paste:
        if (ops::paste(owner, g.own)) {
            reload();
        }
        break;
    case refresh:
        load_wallpaper();
        fit_wallpaper();
        reload();
        break;
    case line_up:
        g.layouts.erase(layout);
        save_places();
        arrange();
        redraw();
        break;
    case close:
        DestroyWindow(g.main);
        break;
    case large_icons:
    case medium_icons:
    case small_icons:
        view.size = picked == large_icons ? dk::IconSize::big : picked == small_icons ? dk::IconSize::little : dk::IconSize::medium;
        change_view(view);
        break;
    case show_icons:
        view.icons = !view.icons;
        change_view(view);
        break;
    case by_name:
    case by_size:
    case by_type:
    case by_date:
        view.sort = picked == by_size ? dk::Sort::size : picked == by_type ? dk::Sort::type : picked == by_date ? dk::Sort::date : dk::Sort::name;
        change_view(view);
        break;
    case new_folder:
    case new_text:
        make_new(owner, picked == new_folder);
        break;
    case display:
        open_settings(owner, L"display");
        break;
    case personalize:
        open_settings(owner, L"personalization");
        break;
    case terminal:
        open_terminal(owner);
        break;
    case none:
        break;
    }
}

/// Explorer's desktop is the window of class Progman, with helper windows (WorkerW) above it on some Windows
/// versions. Ours stand right over them and under everything else. Without Explorer: at the very bottom.
HWND stand_under() {
    HWND lowest = FindWindowW(L"Progman", nullptr);
    if (lowest == nullptr) {
        return HWND_BOTTOM;
    }
    for (;;) {
        HWND above = GetWindow(lowest, GW_HWNDPREV);
        while (above != nullptr && ours(above)) {
            above = GetWindow(above, GW_HWNDPREV);
        }
        wchar_t name[32] = {};
        if (above == nullptr || GetClassNameW(above, name, 32) == 0 || std::wstring_view(name) != L"WorkerW") {
            return above != nullptr ? above : HWND_TOP;
        }
        lowest = above;
    }
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp);

/// The first window covers the main screen; every other screen gets a window of its own, in the order of their
/// place from the left (then from the top), so that a screen keeps its number while nothing is plugged in or out.
void cover_screens() {
    while (g_surfaces.size() > 1) {
        const HWND side = g_surfaces.back().window;
        g_surfaces.pop_back(); // first: while it is destroyed the window is no longer one of ours
        DestroyWindow(side);
    }
    const HMONITOR main_screen = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO screen = {sizeof(screen)};
    GetMonitorInfoW(main_screen, &screen);
    const RECT& r = screen.rcMonitor;
    SetWindowPos(g.main, stand_under(), r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOACTIVATE);
    struct Found {
        HMONITOR main_screen;
        std::vector<RECT> others;
    } found{main_screen, {}};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT rect, LPARAM data) -> BOOL {
        auto* to = reinterpret_cast<Found*>(data);
        if (monitor != to->main_screen && rect != nullptr) {
            to->others.push_back(*rect);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&found));
    std::sort(found.others.begin(), found.others.end(), [](const RECT& a, const RECT& b) { return a.left != b.left ? a.left < b.left : a.top < b.top; });
    for (const RECT& other : found.others) {
        const HWND side = window(kSideClass, t(Text::desk_title_whole), 800, 600, proc, WS_POPUP | WS_CLIPCHILDREN, WS_EX_TOOLWINDOW);
        if (side == nullptr) {
            continue;
        }
        hook_theme(side);
        paints_itself(side);
        g_surfaces.push_back({side, {}, {}, false});
        SetWindowPos(side, stand_under(), other.left, other.top, other.right - other.left, other.bottom - other.top, SWP_NOACTIVATE);
        ops::accept_drops(side, [] { return g.own; });
        ShowWindow(side, SW_SHOWNOACTIVATE);
    }
    make_canvases();
    fit_wallpaper();
    arrange();
    redraw();
}

void watch_folders() {
    std::vector<SHChangeNotifyEntry> entries;
    const auto free_lists = wil::scope_exit([&] {
        for (const SHChangeNotifyEntry& entry : entries) {
            CoTaskMemFree(const_cast<void*>(static_cast<const void*>(entry.pidl)));
        }
    });
    for (const std::wstring* folder : {&g.own, &g.shared}) {
        PIDLIST_ABSOLUTE list = nullptr;
        if (!folder->empty() && SUCCEEDED(SHParseDisplayName(folder->c_str(), nullptr, &list, 0, nullptr))) {
            entries.push_back({list, FALSE});
        }
    }
    if (!entries.empty()) {
        g.watch = SHChangeNotifyRegister(g.main, SHCNRF_ShellLevel | SHCNRF_InterruptLevel | SHCNRF_NewDelivery,
            SHCNE_CREATE | SHCNE_DELETE | SHCNE_MKDIR | SHCNE_RMDIR | SHCNE_RENAMEITEM | SHCNE_RENAMEFOLDER | SHCNE_UPDATEDIR | SHCNE_UPDATEITEM, kChanged,
            static_cast<int>(entries.size()), entries.data());
    }
}

void on_key(HWND h, WPARAM key) {
    const auto go = [h](dk::Move move) { select(dk::moved(g.where, g.selected, move, screen_of(h))); };
    switch (key) {
    case VK_UP:
        go(dk::Move::up);
        break;
    case VK_DOWN:
        go(dk::Move::down);
        break;
    case VK_LEFT:
        go(dk::Move::left);
        break;
    case VK_RIGHT:
        go(dk::Move::right);
        break;
    case VK_HOME:
        go(dk::Move::first);
        break;
    case VK_END:
        go(dk::Move::last);
        break;
    case VK_RETURN:
        open_icon(h, g.selected);
        break;
    case VK_DELETE:
        remove_selected(h, GetKeyState(VK_SHIFT) < 0);
        break;
    case VK_F5:
        reload();
        break;
    case VK_ESCAPE:
        select(-1);
        break;
    default:
        break;
    }
}

void stop_moving() {
    g.moving = false;
    g.move_to.reset();
    g.pressed = -1;
    redraw();
}

/// The carried icon is let go: on a cell it takes that place, which is remembered for this arrangement of screens.
void drop_moved() {
    const int moved_icon = g.pressed;
    const auto to = g.move_to;
    stop_moving();
    if (moved_icon >= 0 && to && static_cast<std::size_t>(moved_icon) < g.where.size() && g.where[static_cast<std::size_t>(moved_icon)] != *to) {
        const std::string layout = dk::layout_key(grids_now());
        g.layouts[layout] = dk::after_drop(g.icons, g.where, static_cast<std::size_t>(moved_icon), *to);
        dk::trim_layouts(g.layouts, layout);
        save_places();
        arrange();
    }
}

/// The mouse moved with the left button down on an icon. Over our windows the icon is carried to another cell, on
/// this screen or another; off them it is the file that is dragged, into a folder window or a program.
void carry(HWND h, POINT at) {
    POINT on_screen = at;
    ClientToScreen(h, &on_screen);
    const HWND under = WindowFromPoint(on_screen);
    if (!ours(under)) {
        const std::wstring* path = path_of(g.pressed);
        const std::array<std::wstring, 1> paths{path != nullptr ? *path : std::wstring()};
        stop_moving();
        ReleaseCapture();
        if (!paths[0].empty()) {
            ops::drag(h, paths); // returns when the button is released
            SetTimer(g.main, kReload, 300, nullptr);
        }
        return;
    }
    POINT there = on_screen;
    ScreenToClient(under, &there);
    const auto to = place_at(under, there);
    if (to != g.move_to) {
        g.move_to = to;
        redraw();
    }
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == settings_message()) {
        if (h == g.main) {
            apply_video();
            if (g.whole) sync_menu_bar();
        }
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    switch (msg) {
    case WM_PAINT:
        if (ours(h) && g_surfaces[static_cast<std::size_t>(screen_of(h))].canvas) {
            ValidateRect(h, nullptr);
            render(g_surfaces[static_cast<std::size_t>(screen_of(h))], true);
            return 0;
        }
        paint_buffered(h, [h](HDC dc, const RECT& r) { paint(h, dc, r); });
        return 0;
    case WM_PRINTCLIENT: {
        RECT r{};
        GetClientRect(h, &r);
        Surface* surface = ours(h) ? &g_surfaces[static_cast<std::size_t>(screen_of(h))] : nullptr;
        if (surface != nullptr && surface->wall && !surface->fitted) {
            // the card has the only copy, and this picture is drawn without the card. The copy made for it stays: a
            // program that asks for such a picture once asks again, and reading the wallpaper each time costs far more
            surface->fitted = fitted_for(surface->fitted_size);
            rest_wallpaper();
        }
        paint(h, reinterpret_cast<HDC>(wp), r);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        SetTimer(h, kFit, 120, nullptr); // scaling a big picture for every pixel of a drag would stutter
        if (ours(h)) {
            arrange();
            redraw();
        }
        return 0;
    case WM_TIMER:
        if (wp == kRest) {
            if (!g.video || g.video->failed()) { // a playing video uses its memory all the time
                rest_memory();
            }
            return 0;
        }
        KillTimer(h, wp);
        if (wp == kFit && ours(h)) {
            fit_one(g_surfaces[static_cast<std::size_t>(screen_of(h))]);
        } else if (wp == kReload) {
            reload();
        } else if (wp == kVideoWatch) {
            watch_video();
        }
        return 0;
    case kFrame:
        if (g.gpu) {
            show_frame_card();
        } else {
            show_frame();
        }
        return 0;
    case kCardLost:
        lost_card();
        return 0;
    case kLoaded: {
        const std::unique_ptr<Loaded> loaded(reinterpret_cast<Loaded*>(lp));
        if (loaded && wp == g_reading) {
            show_loaded(std::move(*loaded));
        }
        return 0;
    }
    case WM_DPICHANGED:
        if (!g.whole && lp != 0) { // the preview takes the size Windows proposes for the new scale
            const RECT& to = *reinterpret_cast<const RECT*>(lp);
            SetWindowPos(h, nullptr, to.left, to.top, to.right - to.left, to.bottom - to.top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (ours(h)) { // moved to a screen of another scale, or its scale was changed
            fit_one(g_surfaces[static_cast<std::size_t>(screen_of(h))]);
            arrange();
            redraw();
        }
        return 0;
    case kChanged: {
        // only that something changed matters: the folders are read again, once for a burst of changes
        PIDLIST_ABSOLUTE* items = nullptr;
        LONG event = 0;
        if (const HANDLE lock = SHChangeNotification_Lock(reinterpret_cast<HANDLE>(wp), static_cast<DWORD>(lp), &items, &event)) {
            SHChangeNotification_Unlock(lock);
        }
        SetTimer(g.main, kReload, 300, nullptr);
        return 0;
    }
    case WM_SETTINGCHANGE:
        if (wp == SPI_SETDESKWALLPAPER && h == g.main) {
            load_wallpaper();
            fit_wallpaper();
        }
        return 0;
    case WM_DISPLAYCHANGE:
        if (g.whole && h == g.main) {
            cover_screens();
            sync_menu_bar();
        }
        return 0;
    case WM_WINDOWPOSCHANGING:
        if (g.whole) {
            // whoever raises the window (a click, Alt+Tab): it stays the lowest
            auto* place = reinterpret_cast<WINDOWPOS*>(lp);
            place->hwndInsertAfter = stand_under();
            place->flags &= ~static_cast<UINT>(SWP_NOZORDER);
        }
        return 0;
    case WM_SYSCOMMAND:
        if (g.whole && (wp & 0xFFF0) == SC_CLOSE) {
            return 0; // Alt+F4 on the desktop must not take the desktop away; its menu has the way out
        }
        return DefWindowProcW(h, msg, wp, lp);
    case WM_CLOSE:
        DestroyWindow(g.main); // asked of any screen's window: the desktop is one
        return 0;
    case WM_MOUSEMOVE: {
        const POINT at{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (g.pressed >= 0 && !g.moving && (wp & MK_LBUTTON) != 0 &&
            (std::abs(at.x - g.pressed_at.x) > GetSystemMetrics(SM_CXDRAG) || std::abs(at.y - g.pressed_at.y) > GetSystemMetrics(SM_CYDRAG))) {
            g.moving = true;
            SetCapture(h);
        }
        if (g.moving) {
            carry(h, at);
            return 0;
        }
        const int now = icon_at(h, at);
        if (now != g.hover) {
            g.hover = now;
            redraw();
        }
        if (ours(h)) {
            Surface& surface = g_surfaces[static_cast<std::size_t>(screen_of(h))];
            if (!surface.tracking) {
                TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, h, 0};
                surface.tracking = TrackMouseEvent(&track) != FALSE;
            }
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (ours(h)) {
            g_surfaces[static_cast<std::size_t>(screen_of(h))].tracking = false;
        }
        if (g.hover != -1) {
            g.hover = -1;
            redraw();
        }
        return 0;
    case WM_LBUTTONDOWN: {
        SetFocus(h);
        const POINT at{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        const int index = icon_at(h, at);
        const DWORD now = static_cast<DWORD>(GetMessageTime());
        // the window class takes no double clicks: the second click on the same icon in time is one
        const bool twice = index >= 0 && index == g.last_click && now - g.last_click_time <= GetDoubleClickTime();
        select(index);
        g.pressed = twice ? -1 : index;
        g.pressed_at = at;
        g.last_click = twice ? -1 : index;
        g.last_click_time = now;
        if (twice) {
            open_icon(h, index);
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (g.moving) {
            drop_moved();
            ReleaseCapture();
        }
        g.pressed = -1;
        return 0;
    case WM_CAPTURECHANGED:
        if (g.moving) { // taken away (Alt+Tab, a dialog): nothing moves
            stop_moving();
        }
        return 0;
    case WM_RBUTTONUP: {
        POINT at{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        const int index = icon_at(h, at);
        select(index);
        ClientToScreen(h, &at);
        menu(h, index, at);
        return 0;
    }
    case WM_KEYDOWN:
        on_key(h, wp);
        return 0;
    case WM_DESTROY:
        ops::refuse_drops(h);
        if (h != g.main) {
            return 0; // another screen's window: the list is kept by whoever destroys it
        }
        g.video.reset(); // its thread posts to this window
        while (!g_menu_bars.empty()) {
            DestroyWindow(g_menu_bars.back());
        }
        drop_card();
        g.gpu = false;
        if (g.watch != 0) {
            SHChangeNotifyDeregister(g.watch);
        }
        RemovePropW(h, shellmarks::kDesktopMark);
        while (g_surfaces.size() > 1) {
            const HWND side = g_surfaces.back().window;
            g_surfaces.pop_back();
            DestroyWindow(side);
        }
        g_surfaces.clear();
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR arguments, _In_ int) {
    apply_configured_language();
    if (FAILED(OleInitialize(nullptr))) { // COM, and with it dragging out and dropping in
        return 1;
    }
    const auto ole = wil::scope_exit([] { OleUninitialize(); });
    std::wstring_view rest = arguments != nullptr ? arguments : L"";
    while (!rest.empty() && rest.front() == L' ') {
        rest.remove_prefix(1);
    }
    while (!rest.empty() && rest.back() == L' ') {
        rest.remove_suffix(1);
    }
    if (!rest.empty() && rest != L"--desktop") {
        info(nullptr, t(Text::desk_usage));
        return 2;
    }
    g.whole = rest == L"--desktop";
    // one desktop per session
    const wil::unique_mutex_nothrow only(g.whole ? CreateMutexW(nullptr, FALSE, L"Local\\WinCppDesktopCovers") : nullptr);
    if (g.whole && (!only || GetLastError() == ERROR_ALREADY_EXISTS)) {
        return 0;
    }
    g.own = known_folder(FOLDERID_Desktop);
    g.shared = known_folder(FOLDERID_PublicDesktop);
    g.main = g.whole ? window(kClass, t(Text::desk_title_whole), 800, 600, proc, WS_POPUP | WS_CLIPCHILDREN, WS_EX_TOOLWINDOW)
                     : window(kClass, t(Text::desk_title), 1100, 700, proc);
    if (g.main == nullptr) {
        return 1;
    }
    g_surfaces.push_back({g.main, {}, {}, false});
    make_canvases();
    hook_theme(g.main); // the right-click menus are drawn in the style
    paints_itself(g.main);
    load_view();
    use_icons();
    load_wallpaper();
    load_places();
    if (g.whole) {
        cover_screens();
        SetPropW(g.main, shellmarks::kDesktopMark, reinterpret_cast<HANDLE>(1)); // wincpp-shell looks for it
        create_menu_bar();
    } else {
        fit_wallpaper();
    }
    apply_video();
    reload();
    watch_folders();
    SetTimer(g.main, kRest, g.whole ? 60'000 : 15'000, nullptr); // the desktop waits most of the day: see rest_memory()
    ops::accept_drops(g.main, [] { return g.own; });
    ShowWindow(g.main, g.whole ? SW_SHOWNOACTIVATE : SW_SHOWNORMAL);
    MSG m{};
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    g.system_icons.reset(); // before COM goes: released after it, the pointer crashes the process on its way out
    return static_cast<int>(m.wParam);
}
