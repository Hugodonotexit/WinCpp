// The card in the screen corner: slides in, counts its time down (waiting while the pointer is over it), fades out.
// A click opens the target, the cross only closes.
#include <algorithm>
#include <chrono>

#include <dwmapi.h>

#include <wincpp/text.h>

#include "notify.h"

using namespace wincpp::ui;

namespace wincpp::notify {

namespace {

constexpr int kWidth = 364;
constexpr float kLifeMs = 6500.0F, kInMs = 300.0F, kOutMs = 200.0F;
constexpr const wchar_t* kClass = L"WinCppNotifyCard";

using Clock = std::chrono::steady_clock;

enum class Phase { in, shown, out };
enum class Hot { none, close, button, card };

struct Geometry {
    RECT close{}, title{}, body{};
    std::optional<RECT> button;
    int height = 0;
};

struct Card {
    std::wstring title, body, app;
    bool clicked = false;
    std::optional<std::wstring> open;
    Geometry geo;
    Phase phase = Phase::in;
    Clock::time_point since, last;
    float shown = 0; // ms on screen without the pointer over it
    int x = 0, y = 0;
    bool hover = false;
    Hot hot = Hot::none;
    bool rounded = false; // Windows 11 rounds and borders it; elsewhere a border is drawn
};
Card g;

float ms_since(Clock::time_point then) {
    return std::chrono::duration<float, std::milli>(Clock::now() - then).count();
}

float ease(float t) {
    const float u = 1.0F - std::clamp(t, 0.0F, 1.0F);
    return 1.0F - u * u * u;
}

Geometry geometry(const std::wstring& body, bool button) {
    const int cx = px(kWidth), pad = px(18);
    int title_height = px(22), body_height = 0;
    {
        const wil::unique_hdc_window dc(GetDC(nullptr));
        const wil::unique_hfont title_font = make_font(L"Segoe UI", 11, FW_SEMIBOLD), body_font = make_font(L"Segoe UI", 10);
        RECT r = {0, 0, cx - 2 * pad, 0};
        {
            const auto old = wil::SelectObject(dc.get(), title_font.get());
            DrawTextW(dc.get(), L"Ag", 2, &r, DT_CALCRECT | DT_SINGLELINE);
            title_height = r.bottom;
        }
        if (!body.empty()) {
            const auto old = wil::SelectObject(dc.get(), body_font.get());
            r = {0, 0, cx - 2 * pad, 0};
            DrawTextW(dc.get(), body.data(), static_cast<int>(body.size()), &r, DT_CALCRECT | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX);
            body_height = std::min(static_cast<int>(r.bottom), px(84));
        }
    }
    Geometry geo;
    geo.close = {cx - px(42), px(8), cx - px(8), px(40)};
    geo.title = {pad, px(46), cx - pad, px(46) + title_height};
    geo.body = {pad, geo.title.bottom + px(4), cx - pad, geo.title.bottom + px(4) + body_height};
    int bottom = geo.body.bottom + px(18);
    if (button) {
        geo.button = RECT{pad, bottom - px(4), cx - pad, bottom + px(30)};
        bottom = geo.button->bottom + px(18);
    }
    geo.height = bottom + px(3);
    return geo;
}

void paint(HDC dc, const RECT& r) {
    const Palette& p = palette();
    const Colour back = card_colour();
    fill(dc, r, back);
    if (!g.rounded) {
        fill(dc, {r.left, r.top, r.left + 1, r.bottom}, p.line);
        fill(dc, {r.right - 1, r.top, r.right, r.bottom}, p.line);
        fill(dc, {r.left, r.top, r.right, r.top + 1}, p.line);
    }
    glyph(dc, L"\uEA8F", {px(14), px(12), px(38), px(36)}, p.accent, 11);
    const wil::unique_hfont tiny = make_font(L"Segoe UI", 9), title_font = make_font(L"Segoe UI", 11, FW_SEMIBOLD), body_font = make_font(L"Segoe UI", 10),
                            button_font = make_font(L"Segoe UI", 10, FW_SEMIBOLD);
    {
        const auto old = wil::SelectObject(dc, tiny.get());
        label(dc, g.app.empty() ? L"WinCpp" : g.app, {px(42), px(12), px(260), px(36)}, p.dim, DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
    }
    if (g.hover) {
        if (g.hot == Hot::close) {
            round_rect(dc, g.geo.close, px(10), mix(back, p.text, 0.1F));
        }
        glyph(dc, L"\uE8BB", g.geo.close, p.dim, 8);
    }
    {
        const auto old = wil::SelectObject(dc, title_font.get());
        label(dc, g.title, g.geo.title, p.text, DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    {
        const auto old = wil::SelectObject(dc, body_font.get());
        paragraph(dc, g.body, g.geo.body, mix(p.text, back, 0.25F));
    }
    if (g.geo.button) {
        const Colour ink = ink_on(p.accent);
        round_rect(dc, *g.geo.button, px(10), g.hot == Hot::button ? mix(p.accent, ink, 0.14F) : p.accent);
        const auto old = wil::SelectObject(dc, button_font.get());
        label(dc, t(Text::nt_open), *g.geo.button, ink, DT_CENTER | DT_NOPREFIX);
    }
    // the time left, shrinking; it waits while the pointer is over the card
    const RECT bar = {r.left, r.bottom - px(3), r.right, r.bottom};
    fill(dc, bar, mix(back, p.accent, 0.18F));
    const float left = std::clamp(1.0F - g.shown / kLifeMs, 0.0F, 1.0F);
    fill(dc, {bar.left, bar.top, bar.left + static_cast<int>(static_cast<float>(bar.right - bar.left) * left), bar.bottom}, p.accent);
}

void set_layered(HWND h, bool on) {
    const LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    SetWindowLongPtrW(h, GWL_EXSTYLE, on ? ex | WS_EX_LAYERED : ex & ~static_cast<LONG_PTR>(WS_EX_LAYERED));
    if (on) {
        SetLayeredWindowAttributes(h, 0, 255, LWA_ALPHA);
    }
}

void leave(HWND h) {
    if (g.phase == Phase::out) {
        return;
    }
    g.phase = Phase::out;
    g.since = Clock::now();
    set_layered(h, true);
}

void move(HWND h, float dx, float alpha) {
    SetWindowPos(h, nullptr, g.x + static_cast<int>(dx * static_cast<float>(px(1))), g.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    SetLayeredWindowAttributes(h, 0, static_cast<BYTE>(std::clamp(alpha, 0.0F, 1.0F) * 255.0F), LWA_ALPHA);
}

void tick(HWND h) {
    const float ms = ms_since(g.since);
    const bool moving = motion();
    switch (g.phase) {
    case Phase::in: {
        const float at = moving ? ease(ms / kInMs) : 1.0F;
        move(h, (1.0F - at) * 56.0F, at);
        if (at >= 1.0F) {
            set_layered(h, false); // plain again, so Windows 11 rounds the corners
            g.phase = Phase::shown;
            g.last = Clock::now();
            InvalidateRect(h, nullptr, FALSE);
        }
        break;
    }
    case Phase::shown: {
        if (!g.hover) {
            g.shown += ms_since(g.last);
        }
        g.last = Clock::now();
        const SIZE c = client(h);
        const RECT bar = {0, c.cy - px(3), c.cx, c.cy};
        InvalidateRect(h, &bar, FALSE);
        if (g.shown >= kLifeMs) {
            leave(h);
        }
        break;
    }
    case Phase::out: {
        const float at = moving ? std::min(ms / kOutMs, 1.0F) : 1.0F;
        move(h, at * at * 28.0F, 1.0F - at);
        if (at >= 1.0F) {
            DestroyWindow(h);
        }
        break;
    }
    }
}

Hot hit(POINT at) {
    if (inside(g.geo.close, at)) {
        return Hot::close;
    }
    return g.geo.button && inside(*g.geo.button, at) ? Hot::button : Hot::card;
}

POINT point(LPARAM lp) {
    return {static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
}

LRESULT CALLBACK card_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint_buffered(h, paint);
        return 0;
    case WM_PRINTCLIENT: {
        RECT r{};
        GetClientRect(h, &r);
        paint(reinterpret_cast<HDC>(wp), r);
        return 0;
    }
    case WM_TIMER:
        tick(h);
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        const Hot hot = hit(point(lp));
        if (hot != Hot::card) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
        }
        if (!g.hover || g.hot != hot) {
            g.hover = true;
            g.hot = hot;
            track_leave(h);
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g.hover = false;
        g.hot = Hot::none;
        g.last = Clock::now();
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP:
        if (hit(point(lp)) != Hot::close) {
            g.clicked = true;
            if (g.open) {
                open_target(h, *g.open);
            } else if (!g.app.empty()) {
                AllowSetForegroundWindow(ASFW_ANY); // the program answers the click with a window; ours is the click, so ours is the say
            }
        }
        leave(h);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

/// The top of the highest card already on screen: a new one goes above it.
std::optional<int> highest_card() {
    std::optional<int> top;
    for (HWND other = FindWindowExW(nullptr, nullptr, kClass, nullptr); other != nullptr; other = FindWindowExW(nullptr, other, kClass, nullptr)) {
        RECT r{};
        if (GetWindowRect(other, &r)) {
            top = top ? std::min(*top, static_cast<int>(r.top)) : static_cast<int>(r.top);
        }
    }
    return top;
}

} // namespace

int show_card(const std::wstring& title, const std::wstring& body, const std::optional<std::wstring>& open, const std::wstring& app) {
    const std::optional<int> above = highest_card(); // before this card's own window exists
    g.title = title;
    g.body = body;
    g.open = open;
    g.app = app;
    g.geo = geometry(body, open.has_value());
    const HWND h = window(kClass, title, kWidth, 100, card_proc, WS_POPUP, WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED);
    if (h == nullptr) {
        return 1;
    }
    const COLORREF border = palette().line;
    const DWORD round = DWMWCP_ROUND;
    DwmSetWindowAttribute(h, DWMWA_BORDER_COLOR, &border, sizeof(border));
    g.rounded = SUCCEEDED(DwmSetWindowAttribute(h, DWMWA_WINDOW_CORNER_PREFERENCE, &round, sizeof(round)));
    RECT area{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
    const int gap = px(12);
    g.x = area.right - gap - px(kWidth);
    g.y = above.value_or(area.bottom) - gap - g.geo.height;
    if (g.y < area.top) {
        g.y = area.bottom - gap - g.geo.height; // the column is full: start again at the bottom
    }
    g.since = g.last = Clock::now();
    SetLayeredWindowAttributes(h, 0, 0, LWA_ALPHA);
    SetWindowPos(h, HWND_TOPMOST, g.x + px(56), g.y, px(kWidth), g.geo.height, SWP_NOACTIVATE);
    ShowWindow(h, SW_SHOWNOACTIVATE);
    SetTimer(h, 1, 15, nullptr);
    MSG m{};
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        DispatchMessageW(&m);
    }
    return g.clicked && !g.app.empty() ? kClicked : 0;
}

} // namespace wincpp::notify
