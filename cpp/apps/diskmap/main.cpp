// wincpp-diskmap [X:]  Disk usage treemap on the NTFS MFT (the same reader as wincpp-du).
// Click a folder: go in. Right click / Backspace: up. Ctrl+click: show in Explorer. Tab: next drive. F5: rescan. Esc: quit.
// Needs administrator rights (a raw volume); asks for them through UAC once when it has none.
// shortcuts: one level of the tree at a time, the 300 biggest items; fixed dark colours until the shared style exists.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>

#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/mft.h>
#include <wincpp/processes.h>
#include <wincpp/text.h>
#include <wincpp/treemap.h>

using namespace wincpp;

namespace {

constexpr UINT kScanDone = WM_APP + 1; // lparam: ScanDone*, owned by the receiver
constexpr std::size_t kMaxCells = 300;
constexpr COLORREF kBackground = RGB(24, 24, 28), kAccent = RGB(120, 170, 255), kDim = RGB(150, 150, 160), kWhite = RGB(255, 255, 255);

struct Tree {
    mft::Records records;
    std::unordered_map<std::uint32_t, std::uint64_t> total;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> kids; // biggest first
};

struct ScanDone {
    unsigned generation = 0;
    std::optional<Tree> tree;
    std::wstring error;
};

struct Cell {
    RECT rect = {};
    std::uint32_t id = 0;
};

struct App {
    std::optional<Tree> tree;
    wchar_t drive = L'C';
    std::uint32_t current = mft::kRoot;
    std::wstring status;
    std::vector<Cell> cells;
    std::optional<std::size_t> hot;
    int dpi = 96;
    wil::unique_hfont font;
    unsigned generation = 0; // of the newest scan: the result of an older one is dropped
};

/// The window's state. Touched by the window thread only.
App& app() {
    static App instance;
    return instance;
}

Tree build(mft::Records records) {
    Tree tree;
    tree.total = mft::totals(records, false);
    for (const auto& [id, record] : records) {
        if (id != mft::kRoot && tree.total.contains(id)) {
            tree.kids[record.parent].push_back(id);
        }
    }
    for (auto& [parent, list] : tree.kids) {
        std::sort(list.begin(), list.end(), [&](std::uint32_t a, std::uint32_t b) {
            const std::uint64_t x = tree.total[a], y = tree.total[b];
            return x != y ? x > y : a < b;
        });
    }
    tree.records = std::move(records);
    return tree;
}

/// A stable colour per extension or folder name (folders darker than files).
COLORREF color_of(std::wstring_view name, bool dir) {
    std::wstring_view key = name;
    if (!dir) {
        const std::size_t dot = name.rfind(L'.');
        key = dot == std::wstring_view::npos ? std::wstring_view() : name.substr(dot + 1);
    }
    std::uint32_t hash = 7;
    for (const wchar_t c : key) {
        hash = hash * 31 + static_cast<std::uint32_t>(c >= L'A' && c <= L'Z' ? c + 32 : c);
    }
    const double hue = hash % 360;
    const double s = dir ? 0.28 : 0.42, v = dir ? 0.36 : 0.66; // muted: the map reads calm, the labels stay legible
    const auto channel = [&](double n) {
        const double k = std::fmod(n + hue / 60.0, 6.0);
        return static_cast<BYTE>((v - v * s * std::clamp(std::min(k, 4.0 - k), 0.0, 1.0)) * 255.0);
    };
    return RGB(channel(5), channel(3), channel(1));
}

std::vector<wchar_t> fixed_drives() {
    std::vector<wchar_t> out;
    const DWORD mask = GetLogicalDrives();
    for (wchar_t c = L'A'; c <= L'Z'; ++c) {
        const wchar_t root[] = {c, L':', L'\\', 0};
        if ((mask & (1u << (c - L'A'))) != 0 && GetDriveTypeW(root) == DRIVE_FIXED) {
            out.push_back(c);
        }
    }
    return out;
}

int scaled(int value) {
    return MulDiv(value, app().dpi, 96);
}

void make_font() {
    app().font.reset(CreateFontW(-scaled(15), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI"));
}

void rescan(HWND hwnd, wchar_t drive) {
    App& a = app();
    a.tree.reset();
    a.cells.clear();
    a.hot.reset();
    a.drive = drive;
    a.current = mft::kRoot;
    a.status = tf<Text::diskmap_reading>(drive);
    const unsigned generation = ++a.generation;
    InvalidateRect(hwnd, nullptr, FALSE);
    std::thread([hwnd, drive, generation] {
        auto done = std::make_unique<ScanDone>();
        done->generation = generation;
        auto scanned = mft::scan(drive);
        if (scanned) {
            done->tree = build(std::move(scanned).value());
        } else {
            done->error = scanned.error().message;
        }
        if (PostMessageW(hwnd, kScanDone, 0, reinterpret_cast<LPARAM>(done.get()))) {
            (void)done.release(); // the window procedure owns it now
        }
    }).detach();
}

void paint(HWND hwnd) {
    PAINTSTRUCT ps = {};
    const auto dc = wil::BeginPaint(hwnd, &ps);
    RECT client = {};
    GetClientRect(hwnd, &client);
    const int w = client.right, h = client.bottom;
    if (w <= 0 || h <= 0) {
        return;
    }
    // drawn off screen and copied in one go: no flicker
    const wil::unique_hdc mem(CreateCompatibleDC(dc.get()));
    const wil::unique_hbitmap bitmap(CreateCompatibleBitmap(dc.get(), w, h));
    const auto old_bitmap = wil::SelectObject(mem.get(), bitmap.get());
    const auto old_font = wil::SelectObject(mem.get(), app().font.get());
    SetBkMode(mem.get(), TRANSPARENT);

    App& a = app();
    const int top = scaled(44), bottom = scaled(30), margin = scaled(12);
    const auto fill = [&](const RECT& r, COLORREF c) {
        const wil::unique_hbrush brush(CreateSolidBrush(c));
        FillRect(mem.get(), &r, brush.get());
    };
    const auto text = [&](const std::wstring& s, RECT r, COLORREF c, UINT format) {
        SetTextColor(mem.get(), c);
        DrawTextW(mem.get(), s.c_str(), static_cast<int>(s.size()), &r, format);
    };
    const UINT one_line = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX;
    fill(client, kBackground);

    std::wstring head = std::wstring(1, a.drive) + L":";
    std::wstring foot = a.status;
    a.cells.clear();
    if (a.tree) {
        const Tree& tree = *a.tree;
        const auto size_of = [&](std::uint32_t id) {
            const auto it = tree.total.find(id);
            return it == tree.total.end() ? std::uint64_t{0} : it->second;
        };
        std::vector<TreemapItem> items;
        if (const auto kids = tree.kids.find(a.current); kids != tree.kids.end()) {
            for (std::size_t i = 0; i < kids->second.size() && i < kMaxCells; ++i) {
                items.push_back(TreemapItem{kids->second[i], size_of(kids->second[i])});
            }
        }
        const double pad = scaled(8);
        for (const TreemapCell& cell : squarify(items, pad, top, w - 2 * pad, h - top - bottom - pad)) {
            a.cells.push_back(Cell{RECT{static_cast<LONG>(cell.left), static_cast<LONG>(cell.top), static_cast<LONG>(cell.right), static_cast<LONG>(cell.bottom)}, cell.id});
        }
        if (a.hot && *a.hot >= a.cells.size()) {
            a.hot.reset();
        }
        for (std::size_t n = 0; n < a.cells.size(); ++n) {
            const Cell& cell = a.cells[n];
            const mft::Record& record = tree.records.at(cell.id);
            const RECT inner{cell.rect.left + 1, cell.rect.top + 1, cell.rect.right - 1, cell.rect.bottom - 1};
            fill(inner, color_of(record.name, record.dir));
            if (a.hot == n) {
                const wil::unique_hbrush frame(CreateSolidBrush(kWhite));
                FrameRect(mem.get(), &inner, frame.get());
            }
            if (inner.right - inner.left > scaled(70) && inner.bottom - inner.top > scaled(34)) {
                const RECT label{inner.left + 6, inner.top + 4, inner.right - 4, inner.bottom - 2};
                text(record.name + L"\n" + mft::human_size(size_of(cell.id)), label, kWhite, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_END_ELLIPSIS | DT_NOPREFIX);
            }
        }
        head = mft::path_of(tree.records, a.current, a.drive).path + L"    " + mft::human_size(size_of(a.current));
        foot = a.hot ? mft::path_of(tree.records, a.cells[*a.hot].id, a.drive).path + L"    " + mft::human_size(size_of(a.cells[*a.hot].id))
                     : std::wstring(t(Text::diskmap_hint));
    }
    text(head, RECT{margin, 0, w - margin, top}, kAccent, one_line);
    text(foot, RECT{margin, h - bottom, w - margin, h}, kDim, one_line);
    BitBlt(dc.get(), 0, 0, w, h, mem.get(), 0, 0, SRCCOPY);
}

void go_up(HWND hwnd) {
    App& a = app();
    if (a.tree && a.current != mft::kRoot) {
        const auto it = a.tree->records.find(a.current);
        a.current = it == a.tree->records.end() ? mft::kRoot : it->second.parent;
        a.hot.reset();
    }
    InvalidateRect(hwnd, nullptr, FALSE);
}

void on_click(HWND hwnd) {
    App& a = app();
    if (!a.tree || !a.hot || *a.hot >= a.cells.size()) {
        return;
    }
    const std::uint32_t id = a.cells[*a.hot].id;
    const auto record = a.tree->records.find(id);
    if (record == a.tree->records.end()) {
        return;
    }
    if (GetKeyState(VK_CONTROL) < 0) {
        const std::wstring select = L"/select,\"" + mft::path_of(a.tree->records, id, a.drive).path + L"\"";
        ShellExecuteW(hwnd, L"open", L"explorer.exe", select.c_str(), nullptr, SW_SHOWNORMAL);
    } else if (record->second.dir) {
        a.current = id;
        a.hot.reset();
        InvalidateRect(hwnd, nullptr, FALSE);
    }
}

LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    App& a = app();
    switch (message) {
    case WM_CREATE:
        a.dpi = static_cast<int>(GetDpiForWindow(hwnd));
        make_font();
        return 0;
    case WM_DPICHANGED: {
        a.dpi = HIWORD(wparam);
        make_font();
        const RECT* suggested = reinterpret_cast<const RECT*>(lparam);
        SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left, suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_PAINT:
        paint(hwnd);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case kScanDone: {
        const std::unique_ptr<ScanDone> done(reinterpret_cast<ScanDone*>(lparam));
        if (done->generation == a.generation) { // otherwise another scan was started since
            a.tree = std::move(done->tree);
            a.status = std::move(done->error);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        const POINT at{static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam))};
        std::optional<std::size_t> hot;
        for (std::size_t n = 0; n < a.cells.size(); ++n) {
            if (PtInRect(&a.cells[n].rect, at)) {
                hot = n;
                break;
            }
        }
        if (hot != a.hot) {
            a.hot = hot;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONDOWN:
        on_click(hwnd);
        return 0;
    case WM_RBUTTONDOWN:
        go_up(hwnd);
        return 0;
    case WM_KEYDOWN:
        if (wparam == VK_ESCAPE) {
            DestroyWindow(hwnd);
        } else if (wparam == VK_BACK) {
            go_up(hwnd);
        } else if (wparam == VK_F5) {
            rescan(hwnd, a.drive);
        } else if (wparam == VK_TAB) {
            const std::vector<wchar_t> drives = fixed_drives();
            const auto at = std::find(drives.begin(), drives.end(), a.drive);
            if (at != drives.end()) {
                rescan(hwnd, drives[static_cast<std::size_t>(at - drives.begin() + 1) % drives.size()]);
            }
        }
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
    int argc = 0;
    const wil::unique_hlocal_ptr<PWSTR[]> argv(CommandLineToArgvW(GetCommandLineW(), &argc));
    wchar_t drive = L'C';
    bool asked = false; // this copy was started by the UAC request below
    for (int i = 1; argv && i < argc; ++i) {
        const std::wstring_view arg = argv[i];
        if (arg == L"--elevated") {
            asked = true;
        } else if (arg.size() == 2 && arg[1] == L':' && (arg[0] | 0x20) >= L'a' && (arg[0] | 0x20) <= L'z') {
            drive = static_cast<wchar_t>(arg[0] & ~0x20);
        }
    }
    if (!is_elevated()) {
        // Asked for once at most: where Windows cannot raise this token, a copy that asked again would start the next one forever.
        if (asked) {
            MessageBoxW(nullptr, std::wstring(t(Text::diskmap_need_admin)).c_str(), std::wstring(t(Text::diskmap_title)).c_str(), MB_ICONWARNING);
            return 1;
        }
        relaunch_elevated(std::wstring(1, drive) + L": --elevated");
        return 0;
    }

    WNDCLASSW window_class = {};
    window_class.lpfnWndProc = window_proc;
    window_class.hInstance = instance;
    window_class.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.lpszClassName = L"WinCppDiskMap";
    if (RegisterClassW(&window_class) == 0) {
        return 1;
    }
    const std::wstring title(t(Text::diskmap_title));
    const HWND hwnd = CreateWindowExW(0, window_class.lpszClassName, title.c_str(), WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 1280, 800, nullptr, nullptr, instance, nullptr);
    if (hwnd == nullptr) {
        return 1;
    }
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    ShowWindow(hwnd, show);
    rescan(hwnd, drive);

    MSG message = {};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return 0;
}
