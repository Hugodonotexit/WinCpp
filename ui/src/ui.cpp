#include <wincpp/ui/ui.h>

#include <wincpp/ui/place.h>

#include <algorithm>

#include <objidl.h>

namespace Gdiplus { // its header wants the min and max macros the build turns off
using std::max;
using std::min;
} // namespace Gdiplus
#include <gdiplus.h>

namespace wincpp::ui {

namespace {

/// GDI+ is started at the first rounded shape and stays for the program's life.
bool smooth_ready() {
    static const bool ready = [] {
        ULONG_PTR token = 0;
        const Gdiplus::GdiplusStartupInput input;
        return Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok;
    }();
    return ready;
}

Gdiplus::Color smooth_colour(Colour c) {
    return Gdiplus::Color(255, GetRValue(c), GetGValue(c), GetBValue(c));
}

/// A rounded rectangle with smooth edges; `corner` is the corner's whole width, as GDI counts it.
bool smooth_round_rect(HDC dc, const RECT& r, int corner, Colour back, std::optional<Colour> border) {
    const auto w = static_cast<float>(r.right - r.left - 1), h = static_cast<float>(r.bottom - r.top - 1);
    if (w < 1.0F || h < 1.0F || !smooth_ready()) {
        return false;
    }
    const float d = std::min({static_cast<float>(corner), w, h});
    const auto x = static_cast<float>(r.left), y = static_cast<float>(r.top);
    Gdiplus::Graphics g(dc);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    Gdiplus::GraphicsPath path;
    path.AddArc(x, y, d, d, 180.0F, 90.0F);
    path.AddArc(x + w - d, y, d, d, 270.0F, 90.0F);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0F, 90.0F);
    path.AddArc(x, y + h - d, d, d, 90.0F, 90.0F);
    path.CloseFigure();
    const Gdiplus::SolidBrush brush(smooth_colour(back));
    const Gdiplus::Pen pen(smooth_colour(border.value_or(back)), 1.0F);
    return g.FillPath(&brush, &path) == Gdiplus::Ok && g.DrawPath(&pen, &path) == Gdiplus::Ok;
}

constexpr wchar_t kKindProp[] = L"wincpp-kind", kActiveProp[] = L"wincpp-active";

} // namespace

int px(int v) noexcept {
    return MulDiv(v, static_cast<int>(GetDpiForSystem()), 96);
}

std::wstring text(HWND h) {
    const int n = GetWindowTextLengthW(h);
    std::wstring out(static_cast<std::size_t>(n > 0 ? n : 0), L'\0');
    if (n > 0) {
        out.resize(static_cast<std::size_t>(GetWindowTextW(h, out.data(), n + 1)));
    }
    return out;
}

void set_text(HWND h, std::wstring_view s) {
    SetWindowTextW(h, std::wstring(s).c_str());
}

int msg_box(HWND owner, std::wstring_view s, UINT flags) {
    return MessageBoxW(owner, std::wstring(s).c_str(), L"WinCpp", flags);
}

void info(HWND owner, std::wstring_view s) {
    msg_box(owner, s, MB_ICONINFORMATION);
}

bool confirm(HWND owner, std::wstring_view s) {
    return msg_box(owner, s, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
}

wil::unique_hfont make_font(std::wstring_view face, int pt, int weight) {
    return wil::unique_hfont(CreateFontW(-px(pt * 96 / 72), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, std::wstring(face).c_str()));
}

void warm_font(HFONT font, std::wstring_view sample) {
    const wil::unique_hdc dc(CreateCompatibleDC(nullptr));
    if (!dc) {
        return;
    }
    const HGDIOBJ before = SelectObject(dc.get(), font);
    const std::wstring words = L"Ag" + std::wstring(sample);
    SIZE size = {};
    GetTextExtentPoint32W(dc.get(), words.c_str(), static_cast<int>(words.size()), &size);
    SelectObject(dc.get(), before);
}

HICON app_icon() {
    const HICON own = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
    return own != nullptr ? own : LoadIconW(nullptr, IDI_APPLICATION);
}

HWND window(const wchar_t* class_name, std::wstring_view title, int width, int height, WNDPROC proc, DWORD style, DWORD ex) {
    INITCOMMONCONTROLSEX controls = {sizeof(controls), ICC_LISTVIEW_CLASSES | ICC_TREEVIEW_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    WNDCLASSW wc = {};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = class_name;
    wc.hIcon = app_icon();
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(static_cast<INT_PTR>(COLOR_BTNFACE + 1));
    if (RegisterClassW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return nullptr;
    }
    const Place p = centered(px(width), px(height));
    return CreateWindowExW(ex, class_name, std::wstring(title).c_str(), style, p.x, p.y, p.w, p.h, nullptr, nullptr, wc.hInstance, nullptr);
}

int run(HWND main, std::span<const Key> keys) {
    if (main == nullptr) {
        return 1;
    }
    attach_theme(main);
    animate_open(main);
    ShowWindow(main, SW_SHOW);
    MSG m = {};
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if ((m.message == WM_KEYDOWN || m.message == WM_SYSKEYDOWN) && GetAncestor(m.hwnd, GA_ROOT) == main) {
            const bool ctrl = GetKeyState(VK_CONTROL) < 0, alt = m.message == WM_SYSKEYDOWN && GetKeyState(VK_MENU) < 0;
            bool sent = false;
            for (const Key& k : keys) {
                if (k.alt == alt && (k.alt ? !ctrl : k.ctrl == ctrl) && k.vk == m.wParam) {
                    SendMessageW(main, WM_COMMAND, k.command, 0);
                    sent = true;
                    break;
                }
            }
            if (sent) {
                continue;
            }
        }
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return static_cast<int>(m.wParam);
}

HWND ctl(HWND parent, const wchar_t* class_name, std::wstring_view label_text, DWORD style, DWORD ex, UINT id) {
    const HWND h = CreateWindowExW(ex, class_name, std::wstring(label_text).c_str(), WS_CHILD | WS_VISIBLE | style, 0, 0, 0, 0, parent,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(ui_font()), TRUE);
    return h;
}

void place(HWND h, int x, int y, int cx, int cy) {
    MoveWindow(h, x, y, cx > 0 ? cx : 0, cy > 0 ? cy : 0, TRUE);
}

SIZE client(HWND h) {
    RECT r = {};
    GetClientRect(h, &r);
    return {r.right, r.bottom};
}

void set_kind(HWND button, Kind kind) {
    SetPropW(button, kKindProp, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(kind)));
}

void set_glyph(HWND button, wchar_t glyph) {
    SetPropW(button, L"wincpp-glyph", reinterpret_cast<HANDLE>(static_cast<INT_PTR>(glyph)));
}

void set_glyph_colour(HWND button, Colour colour) {
    SetPropW(button, L"wincpp-glyph-colour", reinterpret_cast<HANDLE>(static_cast<INT_PTR>(colour | 0x1000000U))); // the bit tells black from none
}

int command_width(HWND button) {
    const std::wstring caption = text(button);
    const bool picture = GetPropW(button, L"wincpp-glyph") != nullptr;
    if (caption.empty()) {
        return px(36);
    }
    int words = 0;
    if (const HDC dc = GetDC(button); dc != nullptr) {
        const HGDIOBJ before = SelectObject(dc, ui_font());
        words = text_width(dc, caption);
        SelectObject(dc, before);
        ReleaseDC(button, dc);
    }
    return words + (picture ? px(46) : px(24));
}

void set_tip(HWND control, std::wstring_view tip) {
    static constexpr wchar_t kTipsProp[] = L"wincpp-tips";
    const HWND top = GetAncestor(control, GA_ROOT);
    if (top == nullptr) {
        return;
    }
    auto tips = reinterpret_cast<HWND>(GetPropW(top, kTipsProp));
    if (tips == nullptr) { // one tip window for all the controls of a window; it goes with its owner
        tips = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, top, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (tips == nullptr) {
            return;
        }
        SetPropW(top, kTipsProp, tips);
    }
    std::wstring words(tip);
    TTTOOLINFOW tool = {};
    tool.cbSize = sizeof(tool);
    tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    tool.hwnd = top;
    tool.uId = reinterpret_cast<UINT_PTR>(control);
    tool.lpszText = words.data();
    SendMessageW(tips, TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&tool)); // a second call replaces the text
    SendMessageW(tips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
}

void set_active(HWND button, bool active) {
    SetPropW(button, kActiveProp, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(active ? 1 : 0)));
    InvalidateRect(button, nullptr, FALSE);
}

void fill(HDC dc, const RECT& r, Colour colour) {
    const wil::unique_hbrush brush(CreateSolidBrush(colour));
    FillRect(dc, &r, brush.get());
}

void round_rect(HDC dc, const RECT& r, int radius, Colour back, std::optional<Colour> border) {
    if (radius >= 2 && smooth_round_rect(dc, r, radius, back, border)) {
        return;
    }
    const wil::unique_hpen pen(CreatePen(PS_SOLID, 1, border.value_or(back)));
    const wil::unique_hbrush brush(CreateSolidBrush(back));
    const auto old_pen = wil::SelectObject(dc, pen.get());
    const auto old_brush = wil::SelectObject(dc, brush.get());
    RoundRect(dc, r.left, r.top, r.right, r.bottom, radius, radius);
}

void label(HDC dc, std::wstring_view s, RECT r, Colour colour, UINT format) {
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, colour);
    DrawTextW(dc, s.data(), static_cast<int>(s.size()), &r, format | DT_SINGLELINE | DT_VCENTER);
}

std::wstring_view icon_face() {
    // Windows 11 brought a newer icon font with the same pictures at the same places
    static const bool fluent = [] {
        LOGFONTW wanted = {};
        wanted.lfCharSet = DEFAULT_CHARSET;
        wcsncpy_s(wanted.lfFaceName, L"Segoe Fluent Icons", _TRUNCATE);
        bool found = false;
        const HDC screen = GetDC(nullptr);
        EnumFontFamiliesExW(screen, &wanted, [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM data) -> int {
            *reinterpret_cast<bool*>(data) = true;
            return 0;
        }, reinterpret_cast<LPARAM>(&found), 0);
        ReleaseDC(nullptr, screen);
        return found;
    }();
    return fluent ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets";
}

void glyph(HDC dc, std::wstring_view g, RECT r, Colour colour, int pt) {
    const wil::unique_hfont font = make_font(icon_face(), pt);
    const auto old = wil::SelectObject(dc, font.get());
    label(dc, g, r, colour, DT_CENTER | DT_NOPREFIX);
}

int text_width(HDC dc, std::wstring_view s) {
    SIZE size = {};
    GetTextExtentPoint32W(dc, s.data(), static_cast<int>(s.size()), &size);
    return size.cx;
}

void bring_forward(HWND h) {
    if (IsIconic(h)) {
        ShowWindow(h, SW_RESTORE);
    }
    SetForegroundWindow(h);
}

void paint_buffered(HWND h, const std::function<void(HDC, const RECT&)>& draw) {
    PAINTSTRUCT ps = {};
    const HDC dc = BeginPaint(h, &ps);
    RECT r = {};
    GetClientRect(h, &r);
    if (dc != nullptr && r.right > 0 && r.bottom > 0) {
        const wil::unique_hdc mem(CreateCompatibleDC(dc));
        const wil::unique_hbitmap bitmap(CreateCompatibleBitmap(dc, r.right, r.bottom));
        if (mem && bitmap) {
            const auto old = wil::SelectObject(mem.get(), bitmap.get());
            draw(mem.get(), r);
            BitBlt(dc, 0, 0, r.right, r.bottom, mem.get(), 0, 0, SRCCOPY);
        }
    }
    EndPaint(h, &ps);
}

} // namespace wincpp::ui
