#include <wincpp/ui/ui.h>

#include <wincpp/ui/place.h>

namespace wincpp::ui {

namespace {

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

HWND window(const wchar_t* class_name, std::wstring_view title, int width, int height, WNDPROC proc, DWORD style, DWORD ex) {
    INITCOMMONCONTROLSEX controls = {sizeof(controls), ICC_LISTVIEW_CLASSES | ICC_TREEVIEW_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&controls);
    WNDCLASSW wc = {};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = class_name;
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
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
        if (m.message == WM_KEYDOWN && GetAncestor(m.hwnd, GA_ROOT) == main) {
            const bool ctrl = GetKeyState(VK_CONTROL) < 0;
            bool sent = false;
            for (const Key& k : keys) {
                if (k.ctrl == ctrl && k.vk == m.wParam) {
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

void set_active(HWND button, bool active) {
    SetPropW(button, kActiveProp, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(active ? 1 : 0)));
    InvalidateRect(button, nullptr, FALSE);
}

void fill(HDC dc, const RECT& r, Colour colour) {
    const wil::unique_hbrush brush(CreateSolidBrush(colour));
    FillRect(dc, &r, brush.get());
}

void round_rect(HDC dc, const RECT& r, int radius, Colour back, std::optional<Colour> border) {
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

void glyph(HDC dc, std::wstring_view g, RECT r, Colour colour, int pt) {
    const wil::unique_hfont font = make_font(L"Segoe MDL2 Assets", pt);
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
