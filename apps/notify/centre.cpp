// The notification centre: the history grouped by day, a "do not disturb" switch and "clear all".
#include <algorithm>
#include <vector>

#include <wincpp/files.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>

#include "history.h"
#include "notify.h"

using namespace wincpp::ui;

namespace wincpp::notify {

namespace {

constexpr int kHead = 116;
constexpr UINT kListId = 1;
constexpr UINT_PTR kKnobTimer = 3;
enum class Hot { none, quiet_switch, clear };

struct State {
    HWND list = nullptr;
    std::vector<Entry> entries;
    Hot hot = Hot::none;
    float knob = 0; // 0 off .. 1 on, moving towards quiet()
};
State g;

struct Controls {
    RECT area, pill, clear; // the switch with its label, the switch itself, the clear button
};
Controls controls(HWND h) {
    const SIZE c = client(h);
    // a row under the title: the switch on the left, clearing on the right
    const int top = px(68), bottom = px(100);
    Controls out{};
    out.clear = {c.cx - px(20) - px(118), top, c.cx - px(20), bottom};
    out.pill = {px(24) + px(122), top + px(6), px(24) + px(162), bottom - px(6)};
    out.area = {px(16), top, out.pill.right + px(4), bottom};
    return out;
}

void paint(HWND h, HDC dc, const RECT& r) {
    const Palette& p = palette();
    const Controls c = controls(h);
    fill(dc, r, p.bg);
    const wil::unique_hfont title = make_font(L"Segoe UI", 18, FW_SEMIBOLD), plain = make_font(L"Segoe UI", 10), strong = make_font(L"Segoe UI", 13, FW_SEMIBOLD);
    {
        const auto old = wil::SelectObject(dc, title.get());
        label(dc, t(Text::nt_title), {px(24), px(14), r.right - px(24), px(62)}, p.text, DT_LEFT | DT_END_ELLIPSIS);
    }
    const auto old = wil::SelectObject(dc, plain.get());
    label(dc, t(Text::nt_quiet), {px(24), c.area.top, c.pill.left - px(10), c.area.bottom}, p.text, DT_LEFT);
    const float k = g.knob;
    const int tall = c.pill.bottom - c.pill.top;
    round_rect(dc, c.pill, tall, mix(p.bg, p.accent, k), mix(p.dim, p.accent, k));
    const int d = tall - px(8) + (g.hot == Hot::quiet_switch ? px(2) : 0);
    const int kx = c.pill.left + px(4) + static_cast<int>(static_cast<float>((c.pill.right - c.pill.left) - px(8) - d) * k);
    const int ky = (c.pill.top + c.pill.bottom - d) / 2;
    round_rect(dc, {kx, ky, kx + d, ky + d}, d, mix(p.dim, ink_on(p.accent), k));
    if (g.hot == Hot::clear) {
        round_rect(dc, c.clear, px(12), p.hover);
    }
    label(dc, t(Text::nt_clear), c.clear, g.entries.empty() ? mix(p.dim, p.bg, 0.4F) : p.text, DT_CENTER);
    if (g.entries.empty()) {
        const int mid = (px(kHead) + r.bottom) / 2;
        glyph(dc, L"\uEA8F", {r.left, mid - px(90), r.right, mid - px(20)}, mix(p.dim, p.bg, 0.3F), 32);
        label(dc, t(Text::nt_empty_hint), {r.left, mid + px(20), r.right, mid + px(44)}, p.dim, DT_CENTER);
        const auto bold = wil::SelectObject(dc, strong.get());
        label(dc, t(Text::nt_empty), {r.left, mid - px(10), r.right, mid + px(18)}, p.text, DT_CENTER);
    }
}

void draw_entry(const DRAWITEMSTRUCT& d) {
    if (d.itemID >= g.entries.size()) {
        return;
    }
    const Entry& e = g.entries[d.itemID];
    const Palette& p = palette();
    const HDC dc = d.hDC;
    const RECT r = d.rcItem;
    fill(dc, r, p.bg);
    const wil::unique_hfont strong = make_font(L"Segoe UI", 10, FW_SEMIBOLD), plain = make_font(L"Segoe UI", 10), tiny = make_font(L"Segoe UI", 9);
    if (e.day) {
        const auto old = wil::SelectObject(dc, strong.get());
        label(dc, e.title, {r.left + px(6), r.top + px(12), r.right, r.bottom}, p.dim, DT_LEFT | DT_NOPREFIX);
        return;
    }
    const RECT card = {r.left, r.top + px(4), r.right - px(4), r.bottom - px(4)};
    round_rect(dc, card, px(16), card_colour(), (d.itemState & ODS_SELECTED) != 0 ? p.accent : p.line);
    glyph(dc, L"\uEA8F", {card.left + px(14), card.top + px(14), card.left + px(50), card.top + px(50)}, p.accent, 16);
    int time_width = 0;
    {
        const auto old = wil::SelectObject(dc, tiny.get());
        time_width = text_width(dc, e.time);
        label(dc, e.time, {card.right - px(16) - time_width, card.top + px(12), card.right - px(16), card.top + px(36)}, p.dim, DT_RIGHT | DT_NOPREFIX);
    }
    const int x = card.left + px(62);
    {
        const auto old = wil::SelectObject(dc, strong.get());
        label(dc, e.title, {x, card.top + px(12), card.right - px(28) - time_width, card.top + px(36)}, p.text, DT_LEFT | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    {
        const auto old = wil::SelectObject(dc, plain.get());
        paragraph(dc, e.text, {x, card.top + px(38), e.open.empty() ? card.right - px(16) : card.right - px(42), card.bottom - px(10)}, mix(p.text, p.bg, 0.3F));
    }
    if (!e.open.empty()) {
        // double click opens it
        glyph(dc, L"\uE8A7", {card.right - px(38), card.bottom - px(34), card.right - px(12), card.bottom - px(10)}, p.dim, 9);
    }
}

void load(HWND h) {
    std::wstring all;
    if (const auto file = history_file()) {
        const auto bytes = read_file(*file);
        if (bytes && bytes.value()) {
            all = to_wide(*bytes.value());
        }
    }
    all = merged(all, other_programs());
    g.entries = entries(all, stamp().substr(0, 10), stamp(1).substr(0, 10), t(Text::nt_today), t(Text::nt_yesterday));
    SendMessageW(g.list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(g.list, LB_RESETCONTENT, 0, 0);
    for (std::size_t i = 0; i < g.entries.size(); ++i) {
        SendMessageW(g.list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L""));
    }
    SendMessageW(g.list, WM_SETREDRAW, TRUE, 0);
    ShowWindow(g.list, g.entries.empty() ? SW_HIDE : SW_SHOW);
    InvalidateRect(g.list, nullptr, TRUE);
    InvalidateRect(h, nullptr, FALSE);
}

void toggle_quiet(HWND h) {
    if (const auto flag = quiet_flag()) {
        if (quiet()) {
            DeleteFileW(flag->c_str());
        } else {
            std::error_code ec;
            std::filesystem::create_directories(flag->parent_path(), ec);
            const wil::unique_hfile made(CreateFileW(flag->c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        }
    }
    SetTimer(h, kKnobTimer, 15, nullptr);
}

void knob_step(HWND h) {
    const float target = quiet() ? 1.0F : 0.0F;
    const float step = motion() ? 15.0F / 160.0F : 1.0F;
    g.knob = target > g.knob ? std::min(g.knob + step, target) : std::max(g.knob - step, target);
    const RECT area = controls(h).area;
    InvalidateRect(h, &area, FALSE);
    if (g.knob == target) {
        KillTimer(h, kKnobTimer);
    }
}

void clear_all(HWND h) {
    if (g.entries.empty() || !confirm(h, t(Text::nt_clear_ask))) {
        return;
    }
    if (const auto file = history_file()) {
        DeleteFileW(file->c_str());
    }
    forget_other_programs();
    load(h);
}

void mouse_move(HWND h, POINT at) {
    const Controls c = controls(h);
    const Hot hot = inside(c.area, at) ? Hot::quiet_switch : !g.entries.empty() && inside(c.clear, at) ? Hot::clear : Hot::none;
    if (hot != Hot::none) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
    }
    if (hot != g.hot) {
        g.hot = hot;
        track_leave(h);
        InvalidateRect(h, nullptr, FALSE);
    }
}

LRESULT CALLBACK centre_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        g.list = ctl(h, L"LISTBOX", L"", WS_VSCROLL | LBS_OWNERDRAWVARIABLE | LBS_NOINTEGRALHEIGHT | LBS_NOTIFY, 0, kListId);
        g.knob = quiet() ? 1.0F : 0.0F;
        load(h);
        return 0;
    case WM_SIZE: {
        const SIZE c = client(h);
        place(g.list, px(16), px(kHead), c.cx - px(24), c.cy - px(kHead) - px(12));
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint_buffered(h, [h](HDC dc, const RECT& r) { paint(h, dc, r); });
        return 0;
    case WM_PRINTCLIENT: { // a screenshot or an animation asks for the picture without WM_PAINT
        RECT r{};
        GetClientRect(h, &r);
        paint(h, reinterpret_cast<HDC>(wp), r);
        return 0;
    }
    case WM_MEASUREITEM: {
        auto* m = reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
        const bool day = m->itemID < g.entries.size() && g.entries[m->itemID].day;
        m->itemHeight = static_cast<UINT>(px(day ? 38 : 96));
        return TRUE;
    }
    case WM_DRAWITEM:
        draw_entry(*reinterpret_cast<const DRAWITEMSTRUCT*>(lp));
        return TRUE;
    case WM_ACTIVATE:
        if (LOWORD(wp) != WA_INACTIVE) {
            load(h); // a notification may have come while the window was behind
        }
        return 0;
    case WM_TIMER:
        if (wp == kKnobTimer) {
            knob_step(h);
        }
        return 0;
    case WM_MOUSEMOVE:
        mouse_move(h, {static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))});
        return 0;
    case WM_MOUSELEAVE:
        g.hot = Hot::none;
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP:
        if (g.hot == Hot::quiet_switch) {
            toggle_quiet(h);
        } else if (g.hot == Hot::clear) {
            clear_all(h);
        }
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == kListId && HIWORD(wp) == LBN_DBLCLK) {
            const LRESULT at = SendMessageW(g.list, LB_GETCURSEL, 0, 0);
            if (at >= 0 && static_cast<std::size_t>(at) < g.entries.size()) {
                const Entry& e = g.entries[static_cast<std::size_t>(at)];
                if (!e.day && !e.open.empty()) {
                    open_target(h, e.open);
                }
            }
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace

int show_centre() {
    const HWND h = window(L"WinCppNotifyCentre", t(Text::nt_title), 520, 660, centre_proc);
    return run(h);
}

} // namespace wincpp::notify
