#include "rowsview.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>

#include <wincpp/text.h>
#include <wincpp/ui/place.h>
#include <wincpp/ui/ui.h>

#include <windowsx.h>

using namespace wincpp::ui;

namespace wincpp::settings {

namespace {

struct View {
    std::vector<Row> rows;
    int scroll = 0;                   // logical pixels
    std::optional<std::size_t> hover; // under the pointer
    std::optional<std::size_t> focus; // picked with the keys
    bool tracking = false;            // WM_MOUSELEAVE was asked for
    std::optional<std::size_t> drag;  // the slider row held with the mouse
    std::optional<int> bar_drag;      // the scroll knob is held: how far under its top
    bool bar_hot = false;             // the pointer is over the scroll bar
};
View g;

constexpr int kMargin = 16;
constexpr int kWidest = 1000; // rows do not stretch over a wide window: the value would stand far from its name

/// Physical pixels back to logical ones.
int logical(int physical) {
    const int one = px(1000);
    return one > 0 ? physical * 1000 / one : physical;
}

/// Where the rows run, left to right, in a view `width` physical pixels wide.
std::pair<int, int> span_of(int width) {
    if (is_fluent(current_style())) {
        const auto [first, last] = cards_span(logical(width));
        return {px(first), px(last)};
    }
    const int left = px(kMargin);
    return {left, std::max(std::min(width - left, left + px(kWidest)), left)};
}

int view_height(HWND h) {
    return logical(static_cast<int>(client(h).cy)) - kMargin;
}

void fix_scroll(HWND h) {
    g.scroll = clamp_scroll(g.scroll, content_height(g.rows), view_height(h));
}

/// The scroll bar: a thin knob at the right edge, as Windows 11 draws it. Its track in physical pixels, top and bottom.
std::pair<int, int> bar_track(HWND h) {
    return {px(6), std::max(static_cast<int>(client(h).cy) - px(6), px(6))};
}

/// The knob in the track's own pixels; the page and what is seen of it are counted in physical pixels too.
Knob bar_knob(HWND h) {
    const auto [top, bottom] = bar_track(h);
    return scroll_knob(px(g.scroll), px(content_height(g.rows)), px(view_height(h)), bottom - top, px(28));
}

bool over_bar(HWND h, int x) {
    return x >= static_cast<int>(client(h).cx) - px(16) && bar_knob(h).length > 0;
}

/// The knob's top goes to `y` (physical, in the view).
void bar_to(HWND h, int y) {
    const auto [top, bottom] = bar_track(h);
    g.scroll = logical(scroll_of_knob(y - top, px(content_height(g.rows)), px(view_height(h)), bottom - top, px(28)));
    fix_scroll(h);
    g.hover.reset();
    InvalidateRect(h, nullptr, FALSE);
}

/// A row's rectangle in physical pixels.
RECT row_rect(HWND h, std::size_t index) {
    const int top = kMargin / 2 - g.scroll + row_top(g.rows, index);
    const auto [left, right] = span_of(static_cast<int>(client(h).cx));
    return {left, px(top), right, px(top + row_height(g.rows[index]))};
}

/// Where a slider row's track runs, left to right.
std::pair<int, int> track_of(const RECT& row) {
    const int right = row.right - px(14) - px(52); // the percentage stands after it
    return {std::max(right - px(220), (static_cast<int>(row.left) + right) / 2), right};
}

void slide_to(HWND h, std::size_t index, float level) {
    Row& row = g.rows[index];
    level = std::clamp(level, 0.0F, 1.0F);
    if (level != row.level) {
        row.level = level;
        PostMessageW(GetParent(h), kRowSlid, row.id, static_cast<LPARAM>(level * 1000.0F + 0.5F));
        InvalidateRect(h, nullptr, FALSE);
    }
}

void drag_to(HWND h, int x) {
    if (g.drag && *g.drag < g.rows.size()) {
        const auto [left, right] = track_of(row_rect(h, *g.drag));
        slide_to(h, *g.drag, slider_level(x, left, right));
    }
}

void draw_slider(HDC dc, const RECT& r, const Row& row) {
    const Palette& p = palette();
    const auto [left, right] = track_of(r);
    const int middle = (r.top + r.bottom) / 2, at = left + static_cast<int>(static_cast<float>(right - left) * row.level);
    if (is_fluent(current_style())) { // Windows 11: a thin track and a ring with a dot of the accent colour in it
        const Colour mark = row.enabled ? p.accent : p.dim;
        round_rect(dc, {left, middle - px(2), right, middle + px(2)}, px(4), mix(p.hover, p.text, 0.45F));
        round_rect(dc, {left, middle - px(2), at, middle + px(2)}, px(4), mark);
        round_rect(dc, {at - px(10), middle - px(10), at + px(10), middle + px(10)}, px(20), is_light(current_style()) ? rgb(255, 255, 255) : rgb(69, 69, 69), mix(p.hover, p.text, 0.15F));
        round_rect(dc, {at - px(6), middle - px(6), at + px(6), middle + px(6)}, px(12), mark);
        label(dc, std::to_wstring(static_cast<int>(row.level * 100.0F + 0.5F)) + L"%", {right + px(8), r.top, r.right - px(16), r.bottom}, p.text, DT_RIGHT | DT_VCENTER | DT_NOPREFIX);
        return;
    }
    round_rect(dc, {left, middle - px(2), right, middle + px(2)}, px(4), mix(p.bg, p.dim, 0.45F));
    round_rect(dc, {left, middle - px(2), at, middle + px(2)}, px(4), row.enabled ? p.accent : p.dim);
    round_rect(dc, {at - px(7), middle - px(7), at + px(7), middle + px(7)}, px(14), row.enabled ? p.accent : p.dim);
    label(dc, std::to_wstring(static_cast<int>(row.level * 100.0F + 0.5F)) + L"%", {right + px(8), r.top, r.right - px(14), r.bottom}, p.dim, DT_RIGHT | DT_VCENTER | DT_NOPREFIX);
}

void draw_switch(HDC dc, const RECT& r, bool on, bool enabled) {
    const Palette& p = palette();
    if (is_fluent(current_style())) { // off is an outline with a small knob, on is filled with the accent colour
        const Colour grey = mix(p.hover, p.text, enabled ? 0.6F : 0.3F);
        const Colour mark = enabled ? p.accent : mix(p.hover, p.accent, 0.4F);
        round_rect(dc, r, r.bottom - r.top, on ? mark : p.hover, on ? mark : grey);
        const int d = px(12), middle = (r.top + r.bottom) / 2;
        const int x = on ? r.right - px(4) - d : r.left + px(4);
        round_rect(dc, {x, middle - d / 2, x + d, middle - d / 2 + d}, d, on ? ink_on(p.accent) : grey);
        return;
    }
    const Colour track = on ? p.accent : mix(p.bg, p.dim, 0.45F);
    round_rect(dc, r, r.bottom - r.top, enabled ? track : mix(p.bg, track, 0.4F));
    const int d = r.bottom - r.top - px(6);
    const int x = on ? r.right - px(3) - d : r.left + px(3);
    round_rect(dc, {x, r.top + px(3), x + d, r.top + px(3) + d}, d, on ? ink_on(p.accent) : p.bg);
}

/// A card, or its part when it is one with its neighbours: those share their edges, with a line between them.
void draw_card(HDC dc, const RECT& r, const Row& row, int radius, Colour back, Colour border) {
    if (!row.joins_above && !row.joins_below) {
        round_rect(dc, r, radius, back, border);
        return;
    }
    const int saved = SaveDC(dc);
    IntersectClipRect(dc, r.left, r.top, r.right, r.bottom);
    // drawn higher than it is: the corners at a shared edge fall outside
    round_rect(dc, {r.left, r.top - (row.joins_above ? radius * 2 : 0), r.right, r.bottom + (row.joins_below ? radius * 2 : 0)}, radius, back, border);
    RestoreDC(dc, saved);
    if (row.joins_above) {
        fill(dc, {r.left, r.top, r.right, r.top + 1}, border);
    }
}

void paint(HWND h, HDC dc, const RECT& area) {
    const Palette& p = palette();
    fill(dc, area, p.bg);
    const bool fluent = is_fluent(current_style());
    const wil::unique_hfont plain = make_font(font_face(current_style()), 10), small = make_font(font_face(current_style()), 9), strong = make_font(font_face(current_style()), fluent ? 10 : 11, FW_SEMIBOLD);
    const wil::unique_hfont title = make_font(font_face(current_style()), 21, FW_SEMIBOLD);
    const auto [span_left, span_right] = span_of(area.right - area.left);
    const int left = area.left + span_left, right = area.left + span_right;
    const int radius = px(card_radius(current_style()) * 2); // GDI counts the corner's whole width
    const int side = fluent ? px(16) : px(14);
    int top = kMargin / 2 - g.scroll; // logical
    for (std::size_t i = 0; i < g.rows.size(); ++i) {
        const Row& row = g.rows[i];
        const int height = row_height(row);
        const RECT r = {left, px(top), right, px(top + height)};
        top += height + 4 + row.below;
        if (r.bottom < area.top || r.top > area.bottom) {
            continue;
        }
        if (row.kind == RowKind::header) {
            if (fluent && row.title) { // the page's name, as large as Windows 11 writes it
                const auto old = wil::SelectObject(dc, title.get());
                label(dc, row.label, {r.left, r.top, r.right, r.bottom}, p.text, DT_LEFT | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS | DT_NOCLIP);
                continue;
            }
            const auto old = wil::SelectObject(dc, strong.get());
            label(dc, row.label, {r.left + (fluent ? 0 : px(4)), r.top + px(10), r.right, r.bottom}, p.text, DT_LEFT | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
            continue;
        }
        const bool hot = clickable(row) && (g.hover == i || g.focus == i);
        const bool picked = g.focus == i && GetFocus() == h;
        if (fluent) {
            draw_card(dc, r, row, radius, hot ? p.active : p.hover, picked ? p.accent : p.line);
        } else {
            round_rect(dc, r, radius, hot ? p.hover : mix(p.bg, p.hover, 0.45F), picked ? std::optional<Colour>(p.accent) : std::nullopt);
        }
        const auto old = wil::SelectObject(dc, plain.get());
        const Colour ink = row.enabled ? p.text : p.dim;
        int value_right = r.right - side;
        RECT named = r; // the row without its icon
        if (row.icon != nullptr || row.picture != 0) {
            const int size = px(20), y = (r.top + r.bottom - size) / 2;
            if (row.icon != nullptr) {
                DrawIconEx(dc, r.left + side, y, static_cast<HICON>(row.icon), size, size, 0, nullptr, DI_NORMAL);
            } else {
                glyph(dc, std::wstring_view(&row.picture, 1), {r.left + side, y, r.left + side + size, y + size}, !fluent || !row.enabled ? p.dim : p.text, fluent ? 13 : 11);
            }
            named.left += size + px(fluent ? 16 : 12);
        }
        const auto name_it = [&](int name_right) {
            if (row.hint.empty()) {
                label(dc, row.label, {named.left + side, r.top, name_right, r.bottom}, ink, DT_LEFT | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
                return;
            }
            const int middle = (r.top + r.bottom) / 2;
            label(dc, row.label, {named.left + side, middle - px(20), name_right, middle}, ink, DT_LEFT | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
            const auto before = wil::SelectObject(dc, small.get());
            label(dc, row.hint, {named.left + side, middle, name_right, middle + px(18)}, p.dim, DT_LEFT | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        };
        if (row.kind == RowKind::slider) {
            draw_slider(dc, r, row);
            name_it(track_of(r).first - px(10));
            continue;
        }
        std::wstring_view value = row.value;
        if (row.kind == RowKind::toggle) {
            const RECT knob = {r.right - side - px(40), (r.top + r.bottom) / 2 - px(10), r.right - side, (r.top + r.bottom) / 2 + px(10)};
            draw_switch(dc, knob, row.on, row.enabled);
            value_right = knob.left - px(12);
            if (fluent && value.empty()) {
                value = t(row.on ? Text::ui_on : Text::ui_off); // Windows 11 says it in words beside the switch
            }
        } else if (row.kind == RowKind::choice && row.combo) { // a box with an arrow: a list opens under the pointer
            const int lead = row.swatch ? px(24) : 0;
            const int width = std::min(text_width(dc, value) + px(50) + lead, static_cast<int>(r.right - r.left) / 2), middle = (r.top + r.bottom) / 2;
            const RECT box = {r.right - side - width, middle - px(16), r.right - side, middle + px(16)};
            round_rect(dc, box, px(8), mix(p.hover, p.text, !row.enabled ? 0.02F : hot ? 0.1F : 0.06F), mix(p.hover, p.text, 0.12F));
            if (row.swatch) {
                round_rect(dc, {box.left + px(12), middle - px(8), box.left + px(28), middle + px(8)}, px(4), *row.swatch, mix(p.hover, p.text, 0.25F));
            }
            label(dc, value, {box.left + px(12) + lead, box.top, box.right - px(34), box.bottom}, ink, DT_LEFT | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
            glyph(dc, L"\xE70D", {box.right - px(32), box.top, box.right - px(8), box.bottom}, p.dim, 8);
            name_it(box.left - px(12));
            continue;
        } else if (row.kind == RowKind::choice) {
            glyph(dc, L"\xE76C", {r.right - side - px(16), r.top, r.right - side + px(4), r.bottom}, p.dim, 8); // a small arrow: more behind the click
            value_right = r.right - side - px(20);
        } else if (row.kind == RowKind::action && !row.verb.empty()) { // a button says what the click does
            const int width = text_width(dc, row.verb) + px(28), middle = (r.top + r.bottom) / 2;
            const RECT button = {r.right - (fluent ? side : px(10)) - width, middle - px(fluent ? 16 : 14), r.right - (fluent ? side : px(10)), middle + px(fluent ? 16 : 14)};
            round_rect(dc, button, fluent ? px(8) : radius, mix(p.hover, p.text, !row.enabled ? 0.02F : hot ? 0.16F : 0.08F), mix(p.hover, p.text, row.enabled ? 0.2F : 0.08F));
            label(dc, row.verb, button, ink, DT_CENTER | DT_VCENTER | DT_NOPREFIX);
            value_right = button.left - px(12);
        } else if (row.fill) { // how full a drive is; red when little is left
            const float full = std::clamp(*row.fill, 0.0F, 1.0F);
            const int right_end = value_right - px(190), left_end = std::max(right_end - px(200), static_cast<int>(r.left + r.right) / 3), middle = (r.top + r.bottom) / 2;
            if (right_end - left_end > px(40)) {
                round_rect(dc, {left_end, middle - px(3), right_end, middle + px(3)}, px(6), mix(p.hover, p.text, 0.16F));
                round_rect(dc, {left_end, middle - px(3), left_end + std::max(static_cast<int>(static_cast<float>(right_end - left_end) * full), px(6)), middle + px(3)}, px(6),
                    full > 0.9F ? rgb(224, 72, 62) : p.accent);
            }
        }
        const int value_width = std::min(text_width(dc, value) + px(4), static_cast<int>(r.right - r.left) * 6 / 10);
        label(dc, value, {value_right - value_width, r.top, value_right, r.bottom}, row.kind == RowKind::toggle && fluent ? ink : p.dim, DT_RIGHT | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        name_it(value_right - value_width - px(10));
    }
    if (const Knob knob = bar_knob(h); knob.length > 0) { // thin until the pointer comes near
        const bool wide = g.bar_hot || g.bar_drag.has_value();
        const int thick = px(wide ? 6 : 3), x = area.right - px(wide ? 10 : 8), y = area.top + bar_track(h).first + knob.start;
        round_rect(dc, RECT{x, y, x + thick, y + knob.length}, thick, mix(p.bg, p.text, wide ? 0.5F : 0.35F));
    }
}

std::optional<std::size_t> row_under(int y_physical) {
    const auto found = row_at(g.rows, logical(y_physical) + g.scroll - kMargin / 2);
    return found && clickable(g.rows[*found]) ? found : std::nullopt;
}

void click(HWND h, std::size_t index) {
    if (index < g.rows.size() && clickable(g.rows[index]) && g.rows[index].kind != RowKind::slider) {
        PostMessageW(GetParent(h), kRowClicked, g.rows[index].id, 0);
    }
}

/// Scrolls so that the row picked with the keys is on screen.
void reveal(HWND h, std::size_t index) {
    const int top = row_top(g.rows, index), bottom = top + row_height(g.rows[index]);
    if (top < g.scroll) {
        g.scroll = top;
    } else if (bottom > g.scroll + view_height(h)) {
        g.scroll = bottom - view_height(h);
    }
    fix_scroll(h);
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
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
    case WM_SIZE:
        fix_scroll(h);
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_MOUSEMOVE: {
        if (!g.tracking) {
            TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, h, 0};
            g.tracking = TrackMouseEvent(&track) != FALSE;
        }
        if (g.drag) {
            drag_to(h, GET_X_LPARAM(lp));
            return 0;
        }
        if (g.bar_drag) {
            bar_to(h, GET_Y_LPARAM(lp) - *g.bar_drag);
            return 0;
        }
        if (const bool hot = over_bar(h, GET_X_LPARAM(lp)); hot != g.bar_hot) {
            g.bar_hot = hot;
            InvalidateRect(h, nullptr, FALSE);
        }
        const auto now = row_under(GET_Y_LPARAM(lp));
        if (now != g.hover) {
            g.hover = now;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g.tracking = false;
        g.bar_hot = false;
        g.hover.reset();
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN:
        SetFocus(h);
        if (over_bar(h, GET_X_LPARAM(lp))) {
            const Knob knob = bar_knob(h);
            const int in_track = GET_Y_LPARAM(lp) - bar_track(h).first;
            // on the knob: it follows the pointer from where it was caught; beside it: its middle jumps to the pointer
            g.bar_drag = in_track >= knob.start && in_track < knob.start + knob.length ? in_track - knob.start : knob.length / 2;
            SetCapture(h);
            bar_to(h, GET_Y_LPARAM(lp) - *g.bar_drag);
            return 0;
        }
        if (const auto row = row_under(GET_Y_LPARAM(lp)); row && g.rows[*row].kind == RowKind::slider) {
            const auto [left, right] = track_of(row_rect(h, *row));
            if (GET_X_LPARAM(lp) >= left - px(10) && GET_X_LPARAM(lp) <= right + px(10)) {
                g.drag = row;
                g.focus = row;
                SetCapture(h);
                drag_to(h, GET_X_LPARAM(lp));
            }
        }
        return 0;
    case WM_LBUTTONUP:
        if (g.drag || g.bar_drag) {
            ReleaseCapture(); // WM_CAPTURECHANGED ends the drag
        } else if (const auto row = row_under(GET_Y_LPARAM(lp))) {
            click(h, *row);
        }
        return 0;
    case WM_CAPTURECHANGED:
        g.drag.reset();
        g.bar_drag.reset();
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_MOUSEWHEEL:
        g.scroll -= GET_WHEEL_DELTA_WPARAM(wp) * 96 / WHEEL_DELTA;
        fix_scroll(h);
        g.hover.reset();
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_GETDLGCODE:
        return DLGC_WANTARROWS | DLGC_WANTCHARS;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_DOWN || wp == VK_UP) {
            g.focus = next_clickable(g.rows, g.focus, wp == VK_DOWN ? 1 : -1);
            if (g.focus) {
                reveal(h, *g.focus);
            }
        } else if (wp == VK_NEXT || wp == VK_PRIOR) {
            g.scroll += (wp == VK_NEXT ? 1 : -1) * std::max(view_height(h) - 48, 48);
            fix_scroll(h);
        } else if (wp == VK_HOME || wp == VK_END) {
            g.scroll = wp == VK_HOME ? 0 : content_height(g.rows);
            fix_scroll(h);
        } else if ((wp == VK_LEFT || wp == VK_RIGHT) && g.focus && g.rows[*g.focus].kind == RowKind::slider) {
            const Row& row = g.rows[*g.focus];
            const float steps = row.level / row.step + (wp == VK_RIGHT ? 1.0F : -1.0F); // onto a whole step, wherever it stands
            slide_to(h, *g.focus, std::round(steps) * row.step);
        } else if ((wp == VK_RETURN || wp == VK_SPACE) && g.focus) {
            click(h, *g.focus);
        } else {
            return DefWindowProcW(h, msg, wp, lp);
        }
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace

bool sliding() {
    return g.drag.has_value();
}

HWND create_rows_view(HWND parent) {
    static constexpr wchar_t kClass[] = L"WinCppSettingsRows";
    WNDCLASSW wc = {};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClass;
    RegisterClassW(&wc);
    return CreateWindowExW(0, kClass, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS, 0, 0, 0, 0, parent, nullptr, wc.hInstance, nullptr);
}

void pick_row(HWND view, std::wstring_view name) {
    for (std::size_t i = 0; i < g.rows.size(); ++i) {
        if (g.rows[i].label == name && clickable(g.rows[i])) {
            g.focus = i;
            reveal(view, i);
            InvalidateRect(view, nullptr, FALSE);
            return;
        }
    }
}

void set_rows(HWND view, std::vector<Row> rows, bool keep_place) {
    if (g.drag) {
        ReleaseCapture();
        g.drag.reset();
    }
    if (keep_place) { // rows may have come in between: a key or a click must not hit another one than before
        g.scroll = scroll_again(g.rows, g.scroll, rows);
        if (g.focus) {
            g.focus = row_again(g.rows, *g.focus, rows);
        }
    }
    g.rows = std::move(rows);
    if (!keep_place) {
        g.scroll = 0;
        g.focus.reset();
    }
    if (g.focus && (*g.focus >= g.rows.size() || !clickable(g.rows[*g.focus]))) {
        g.focus.reset();
    }
    g.hover.reset();
    fix_scroll(view);
    InvalidateRect(view, nullptr, FALSE);
}

} // namespace wincpp::settings
