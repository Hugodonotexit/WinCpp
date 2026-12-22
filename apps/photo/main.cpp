// wincpp-photo [picture]   Fast picture viewer (WIC decoder, GDI window). The other pictures of the folder are one key away.
// Left/Right, Space, Backspace, PgUp/PgDn: previous / next    Home/End: first / last    wheel: zoom    drag: pan
// double click, F: fit <-> 100%    1: 100%    R / Shift+R: turn right / left    Del: to the Recycle Bin    Esc: close
// shortcuts: only the shown picture is decoded (no preloading of neighbours); formats are the ones Windows has a codec
// for (no own WebP decoder yet). Shown smaller than it is, the picture is scaled by WIC's high-quality filter, once per
// picture and size.
#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlwapi.h>

#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>

#include "image.h"

using namespace wincpp;

namespace {

constexpr UINT kDecoded = WM_APP + 1; // lparam: Decoded*, owned by the receiver
constexpr std::array<std::uint8_t, 3> kBackground = {24, 22, 22}; // B, G, R of the shared graphite
constexpr COLORREF kNoteColor = RGB(0x8e, 0x8e, 0x93);

struct Decoded {
    unsigned generation = 0;
    std::optional<photo::Image> image;
    std::wstring error;
};

struct View {
    double zoom = 1, x = 0, y = 0;
};

struct App {
    std::vector<std::filesystem::path> files;
    std::size_t index = 0;
    std::optional<photo::Image> image;
    std::wstring note;
    std::optional<double> zoom; // none = fit
    double off_x = 0, off_y = 0;
    std::optional<POINT> drag;
    wil::unique_hfont font;
    photo::ScaledCache shrunk_copy; // the picture at the size it is shown at
    unsigned shot = 0; // bumped whenever `image` is replaced: the scaled copy is of the old pixels even at the same size
    unsigned generation = 0; // of the newest load: a decode of an older one that finishes late is dropped
};

/// The window's state. Touched by the window thread only.
App& app() {
    static App instance;
    return instance;
}

SIZE client_size(HWND hwnd) {
    RECT rc = {};
    GetClientRect(hwnd, &rc);
    return SIZE{rc.right, rc.bottom};
}

/// Scale and position of the picture inside a client area of cw x ch.
std::optional<View> view(double cw, double ch) {
    const App& a = app();
    if (!a.image) {
        return std::nullopt;
    }
    const double z = a.zoom ? *a.zoom : std::min({cw / a.image->w, ch / a.image->h, 1.0});
    return View{z, (cw - a.image->w * z) / 2 + a.off_x, (ch - a.image->h * z) / 2 + a.off_y};
}

/// File, place in the folder, size and the zoom it is shown at.
void set_title(HWND hwnd) {
    const App& a = app();
    std::wstring title(t(Text::photo_title));
    if (a.index < a.files.size()) {
        std::wstring text = a.files[a.index].filename().native() + L"  (" + std::to_wstring(a.index + 1) + L"/" + std::to_wstring(a.files.size()) + L")";
        if (a.image) {
            text += L"  " + std::to_wstring(a.image->w) + L"x" + std::to_wstring(a.image->h);
        }
        const SIZE size = client_size(hwnd);
        if (const auto v = view(size.cx, size.cy)) {
            text += L"  " + std::to_wstring(std::lround(v->zoom * 100)) + L" %";
        }
        title = text + L"  - " + title;
    }
    SetWindowTextW(hwnd, title.c_str());
}

void redraw(HWND hwnd) {
    InvalidateRect(hwnd, nullptr, FALSE);
    set_title(hwnd);
}

void load(HWND hwnd) {
    App& a = app();
    a.zoom.reset();
    a.off_x = a.off_y = 0;
    a.shrunk_copy.clear();
    if (a.index >= a.files.size()) {
        a.image.reset();
        a.note.clear();
        redraw(hwnd);
        return;
    }
    a.note = L"...";
    const unsigned generation = ++a.generation;
    std::thread([hwnd, generation, file = a.files[a.index]] {
        const photo::ComScope com(false);
        auto done = std::make_unique<Decoded>();
        done->generation = generation;
        auto image = photo::decode(file, kBackground);
        if (image) {
            done->image = std::move(image).value();
        } else {
            done->error = image.error().message;
        }
        if (PostMessageW(hwnd, kDecoded, 0, reinterpret_cast<LPARAM>(done.get()))) {
            (void)done.release(); // the window procedure owns it now
        }
    }).detach();
    redraw(hwnd);
}

void open(HWND hwnd, const std::filesystem::path& file) {
    App& a = app();
    a.files.clear();
    std::error_code ec;
    const bool folder = std::filesystem::is_directory(file, ec); // its pictures, from the first
    for (std::filesystem::directory_iterator it(folder ? file : file.parent_path(), ec), end; !ec && it != end; it.increment(ec)) {
        if (photo::is_picture(it->path())) {
            a.files.push_back(it->path());
        }
    }
    // as Explorer sorts: "2.jpg" before "10.jpg"
    std::sort(a.files.begin(), a.files.end(), [](const auto& x, const auto& y) { return StrCmpLogicalW(x.filename().c_str(), y.filename().c_str()) < 0; });
    const auto at = std::find_if(a.files.begin(), a.files.end(), [&](const auto& other) { return iequals(other.native(), file.native()); });
    if (folder) {
        a.index = 0; // without a picture in it the window shows its hint
    } else if (at == a.files.end()) {
        a.files.insert(a.files.begin(), file); // not a known extension, or the folder cannot be listed: still try it
        a.index = 0;
    } else {
        a.index = static_cast<std::size_t>(at - a.files.begin());
    }
    load(hwnd);
}

void go_to(HWND hwnd, std::size_t index) {
    App& a = app();
    if (!a.files.empty() && index < a.files.size() && index != a.index) {
        a.index = index;
        load(hwnd);
    }
}

void paint(HWND hwnd) {
    PAINTSTRUCT ps = {};
    const auto dc = wil::BeginPaint(hwnd, &ps);
    RECT client = {};
    GetClientRect(hwnd, &client);
    const int cw = client.right, ch = client.bottom;
    if (cw <= 0 || ch <= 0) {
        return;
    }
    const wil::unique_hdc mem(CreateCompatibleDC(dc.get()));
    const wil::unique_hbitmap bitmap(CreateCompatibleBitmap(dc.get(), cw, ch));
    const auto old_bitmap = wil::SelectObject(mem.get(), bitmap.get());
    {
        const wil::unique_hbrush brush(CreateSolidBrush(RGB(kBackground[2], kBackground[1], kBackground[0])));
        FillRect(mem.get(), &client, brush.get());
    }
    App& a = app();
    if (const auto v = view(cw, ch)) {
        const photo::Image& image = *a.image;
        const int dw = static_cast<int>(std::lround(image.w * v->zoom)), dh = static_cast<int>(std::lround(image.h * v->zoom));
        // smaller than it is: the high-quality copy for this picture at this size (made once), drawn 1:1
        const bool shrunk = v->zoom < 1.0 && dw > 0 && dh > 0;
        if (shrunk && a.shrunk_copy.get(a.shot, dw, dh).empty()) {
            if (auto pixels = photo::scaled(image, dw, dh)) {
                a.shrunk_copy.set(a.shot, dw, dh, std::move(*pixels));
            }
        }
        const auto fitted = shrunk ? a.shrunk_copy.get(a.shot, dw, dh) : std::span<const std::uint8_t>();
        const int sw = fitted.empty() ? image.w : dw, sh = fitted.empty() ? image.h : dh;
        BITMAPINFO info = {};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = sw;
        info.bmiHeader.biHeight = -sh; // top-down
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        SetStretchBltMode(mem.get(), v->zoom < 1.0 ? HALFTONE : COLORONCOLOR);
        SetBrushOrgEx(mem.get(), 0, 0, nullptr);
        StretchDIBits(mem.get(), static_cast<int>(v->x), static_cast<int>(v->y), dw, dh, 0, 0, sw, sh, fitted.empty() ? image.bgra.data() : fitted.data(), &info, DIB_RGB_COLORS, SRCCOPY);
    } else {
        const auto old_font = wil::SelectObject(mem.get(), a.font.get());
        SetBkMode(mem.get(), TRANSPARENT);
        SetTextColor(mem.get(), kNoteColor);
        const std::wstring text = a.files.empty() ? std::wstring(t(Text::photo_hint)) : a.note;
        RECT area = client;
        DrawTextW(mem.get(), text.c_str(), static_cast<int>(text.size()), &area, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    }
    BitBlt(dc.get(), 0, 0, cw, ch, mem.get(), 0, 0, SRCCOPY);
}

/// Moves the current file to the Recycle Bin (Explorer asks first) and shows the next picture.
void delete_current(HWND hwnd) {
    App& a = app();
    if (a.index >= a.files.size()) {
        return;
    }
    std::wstring from = a.files[a.index].native();
    from.push_back(L'\0'); // the list ends with a double zero
    SHFILEOPSTRUCTW operation = {};
    operation.hwnd = hwnd;
    operation.wFunc = FO_DELETE;
    operation.pFrom = from.c_str();
    operation.fFlags = FOF_ALLOWUNDO;
    if (SHFileOperationW(&operation) == 0 && !operation.fAnyOperationsAborted) {
        a.files.erase(a.files.begin() + static_cast<std::ptrdiff_t>(a.index));
        a.index = std::min(a.index, a.files.empty() ? 0 : a.files.size() - 1);
        a.image.reset();
        load(hwnd);
    }
}

void zoom_at(HWND hwnd, POINT at, double factor) {
    App& a = app();
    const SIZE size = client_size(hwnd);
    const auto v = view(size.cx, size.cy);
    if (!v) {
        return;
    }
    const double z = std::clamp(v->zoom * factor, 0.02, 32.0);
    // keep the image point under the cursor where it is
    const double u = (at.x - v->x) / v->zoom, w = (at.y - v->y) / v->zoom;
    a.off_x = at.x - u * z - (size.cx - a.image->w * z) / 2;
    a.off_y = at.y - w * z - (size.cy - a.image->h * z) / 2;
    a.zoom = z;
    redraw(hwnd);
}

void fit_or(HWND hwnd, std::optional<double> zoom) {
    App& a = app();
    a.zoom = zoom;
    a.off_x = a.off_y = 0;
    redraw(hwnd);
}

void on_key(HWND hwnd, WPARAM key) {
    App& a = app();
    const std::size_t last = a.files.empty() ? 0 : a.files.size() - 1;
    switch (key) {
    case VK_ESCAPE: DestroyWindow(hwnd); break;
    case VK_RIGHT: case VK_SPACE: case VK_NEXT: go_to(hwnd, std::min(a.index + 1, last)); break;
    case VK_LEFT: case VK_BACK: case VK_PRIOR: go_to(hwnd, a.index == 0 ? 0 : a.index - 1); break;
    case VK_HOME: go_to(hwnd, 0); break;
    case VK_END: go_to(hwnd, last); break;
    case VK_DELETE: delete_current(hwnd); break;
    case 'R': // a quarter turn right (Shift: left); the view fits again
        if (a.image) {
            a.image = photo::turned(*a.image, GetKeyState(VK_SHIFT) >= 0);
            ++a.shot;
            a.shrunk_copy.clear();
            fit_or(hwnd, std::nullopt);
        }
        break;
    case '1': fit_or(hwnd, 1.0); break;
    case 'F': case '0': fit_or(hwnd, std::nullopt); break;
    default: break;
    }
}

LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    App& a = app();
    const auto point = [&] { return POINT{static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam))}; };
    const auto make_font = [&](UINT dpi) {
        a.font.reset(CreateFontW(-MulDiv(18, static_cast<int>(dpi), 96), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI"));
    };
    switch (message) {
    case WM_CREATE:
        make_font(GetDpiForWindow(hwnd));
        DragAcceptFiles(hwnd, TRUE);
        return 0;
    case WM_DPICHANGED: {
        make_font(HIWORD(wparam));
        const RECT* suggested = reinterpret_cast<const RECT*>(lparam);
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left, suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_PAINT:
        paint(hwnd);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_SIZE:
        redraw(hwnd); // a fitted picture changes its zoom with the window
        return 0;
    case WM_DROPFILES: {
        const HDROP drop = reinterpret_cast<HDROP>(wparam);
        std::wstring file(DragQueryFileW(drop, 0, nullptr, 0), L'\0');
        DragQueryFileW(drop, 0, file.data(), static_cast<UINT>(file.size() + 1));
        DragFinish(drop);
        open(hwnd, file);
        return 0;
    }
    case kDecoded: {
        const std::unique_ptr<Decoded> done(reinterpret_cast<Decoded*>(lparam));
        if (done->generation == a.generation) {
            a.image = std::move(done->image);
            a.note = a.image ? std::wstring() : tf<Text::photo_cannot_open>(done->error);
            ++a.shot; // new pixels: the scaled copy is stale even at the same size
            redraw(hwnd);
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        POINT at = point(); // screen coordinates for this message
        ScreenToClient(hwnd, &at);
        zoom_at(hwnd, at, GET_WHEEL_DELTA_WPARAM(wparam) > 0 ? 1.15 : 1.0 / 1.15);
        return 0;
    }
    case WM_LBUTTONDOWN:
        SetCapture(hwnd);
        a.drag = point();
        return 0;
    case WM_MOUSEMOVE:
        if (a.drag) {
            const POINT at = point();
            a.off_x += at.x - a.drag->x;
            a.off_y += at.y - a.drag->y;
            a.drag = at;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        ReleaseCapture();
        a.drag.reset();
        return 0;
    case WM_CAPTURECHANGED:
        a.drag.reset();
        return 0;
    case WM_LBUTTONDBLCLK:
        fit_or(hwnd, a.zoom ? std::nullopt : std::optional<double>(1.0));
        return 0;
    case WM_KEYDOWN:
        on_key(hwnd, wparam);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, message, wparam, lparam);
    }
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int show) {
    apply_configured_language();
    const photo::ComScope com(true); // the window thread scales pictures and talks to the shell

    WNDCLASSW window_class = {};
    window_class.style = CS_DBLCLKS;
    window_class.lpfnWndProc = window_proc;
    window_class.hInstance = instance;
    window_class.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.lpszClassName = L"WinCppPhoto";
    if (RegisterClassW(&window_class) == 0) {
        return 1;
    }
    const std::wstring title(t(Text::photo_title));
    const HWND hwnd = CreateWindowExW(0, window_class.lpszClassName, title.c_str(), WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1280, 800, nullptr, nullptr, instance, nullptr);
    if (hwnd == nullptr) {
        return 1;
    }
    const BOOL dark = TRUE; // the window is dark inside: the title bar too
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    ShowWindow(hwnd, show);

    int argc = 0;
    const wil::unique_hlocal_ptr<PWSTR[]> argv(CommandLineToArgvW(GetCommandLineW(), &argc));
    if (argv && argc > 1) {
        std::error_code ec;
        const std::filesystem::path file = std::filesystem::absolute(argv[1], ec);
        open(hwnd, ec ? std::filesystem::path(argv[1]) : file);
    }

    MSG message = {};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return 0;
}
