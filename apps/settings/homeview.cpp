#include "homeview.h"

#include <algorithm>
#include <optional>

#include <windowsx.h>

#include <wincpp/ui/style.h>
#include <wincpp/ui/ui.h>

#include "setmodel.h"

namespace wincpp::settings {

using namespace wincpp::ui;

namespace {

constexpr UINT_PTR kRiseTimer = 1;
constexpr ULONGLONG kRiseMs = 320, kStaggerMs = 22; // each tile starts a little after the one before

struct State {
    std::wstring heading;
    std::vector<Tile> tiles, facts;
    std::optional<std::size_t> hover, focus, over_fact;
    bool tracking = false;
    ULONGLONG opened = 0; // tick of the opening motion's start
    bool rising = false;
};
State g; // one home view per program

/// Device pixels to the logical ones the layout is in.
int logical(int device) noexcept {
    return MulDiv(device, 1000, std::max(px(1000), 1));
}

HomePlan boxes(HWND h) {
    RECT r{};
    GetClientRect(h, &r);
    return home_plan(g.facts.size(), g.tiles.size(), logical(r.right), logical(r.bottom));
}

struct Under {
    std::optional<std::size_t> tile, fact;
};

Under under(HWND h, LPARAM lp) {
    const HomePlan plan = boxes(h);
    const int x = logical(GET_X_LPARAM(lp)), y = logical(GET_Y_LPARAM(lp));
    return {home_at(plan.tiles, x, y), home_at(plan.facts, x, y)};
}

bool motion_wanted() {
    BOOL on = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0); // Windows' "animation effects" switch
    return on != FALSE;
}

/// How far tile `index` has come, 0..1.
float progress(std::size_t index) {
    if (!g.rising) {
        return 1.0F;
    }
    const ULONGLONG now = GetTickCount64() - g.opened, start = index * kStaggerMs;
    const float t = now <= start ? 0.0F : std::min(static_cast<float>(now - start) / static_cast<float>(kRiseMs), 1.0F);
    return 1.0F - (1.0F - t) * (1.0F - t) * (1.0F - t); // fast, then settling
}

void paint(HWND h, HDC dc, const RECT& r) {
    const Palette& p = palette();
    const std::wstring face(font_face(current_style()));
    fill(dc, r, p.bg);
    SetBkMode(dc, TRANSPARENT);
    const auto heading_font = make_font(face, 20, FW_SEMIBOLD), title_font = make_font(face, 11, FW_SEMIBOLD), hint_font = make_font(face, 9), fact_font = make_font(face, 10, FW_SEMIBOLD);
    const HGDIOBJ before = SelectObject(dc, heading_font.get());
    label(dc, g.heading, RECT{px(kHomeMargin), px(20), r.right - px(kHomeMargin), px(60)}, p.text, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    const HomePlan plan = boxes(h);
    const std::vector<TileBox>& layout = plan.tiles;
    const bool fluent = is_fluent(current_style());
    const int radius = fluent ? px(card_radius(current_style()) * 2) : is_square(current_style()) ? 0 : px(12);
    constexpr UINT kLine = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS;
    for (std::size_t i = 0; i < plan.facts.size() && i < g.facts.size(); ++i) {
        const TileBox& b = plan.facts[i];
        const Tile& fact = g.facts[i];
        const RECT box{px(b.x), px(b.y), px(b.x + b.w), px(b.y + b.h)};
        if (g.over_fact == i) {
            round_rect(dc, box, radius, p.hover, p.hover);
        }
        glyph(dc, fact.glyph, RECT{box.left + px(12), box.top, box.left + px(44), box.bottom}, p.accent, 16);
        SelectObject(dc, hint_font.get());
        label(dc, fact.title, RECT{box.left + px(54), box.top + px(12), box.right - px(8), box.top + px(32)}, p.dim, kLine);
        SelectObject(dc, fact_font.get());
        label(dc, fact.hint, RECT{box.left + px(54), box.top + px(32), box.right - px(8), box.top + px(54)}, p.text, kLine);
    }
    for (std::size_t i = 0; i < layout.size() && i < g.tiles.size(); ++i) {
        const float shown = progress(i);
        if (shown <= 0.0F) {
            continue;
        }
        const int drop = static_cast<int>(static_cast<float>(px(18)) * (1.0F - shown)); // rises the last few pixels
        const TileBox& b = layout[i];
        const RECT box{px(b.x), px(b.y) + drop, px(b.x + b.w), px(b.y + b.h) + drop};
        const bool hot = g.hover == i, picked = g.focus == i && GetFocus() == h;
        const Colour back = mix(p.bg, hot ? p.active : p.hover, shown * (hot || fluent ? 1.0F : 0.75F));
        round_rect(dc, box, radius, back, picked ? p.accent : mix(p.bg, p.line, shown));
        const Tile& tile = g.tiles[i];
        glyph(dc, tile.glyph, RECT{box.left + px(14), box.top + px(14), box.left + px(46), box.top + px(46)}, mix(p.bg, p.accent, shown), 18);
        SelectObject(dc, title_font.get());
        label(dc, tile.title, RECT{box.left + px(16), box.top + px(52), box.right - px(12), box.top + px(74)}, mix(p.bg, p.text, shown), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        SelectObject(dc, hint_font.get());
        RECT hint{box.left + px(16), box.top + px(78), box.right - px(12), box.bottom - px(8)};
        SetTextColor(dc, mix(p.bg, p.dim, shown));
        DrawTextW(dc, tile.hint.data(), static_cast<int>(tile.hint.size()), &hint, DT_LEFT | DT_TOP | DT_WORDBREAK | DT_NOPREFIX | DT_EDITCONTROL); // up to two lines
    }
    SelectObject(dc, before);
}

void pick(HWND h, const std::vector<Tile>& from, std::size_t index) {
    if (index < from.size()) {
        PostMessageW(GetParent(h), kTilePicked, from[index].id, 0);
    }
}

LRESULT CALLBACK proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint_buffered(h, [h](HDC dc, const RECT& r) { paint(h, dc, r); });
        return 0;
    case WM_PRINTCLIENT: {
        RECT r{};
        GetClientRect(h, &r);
        paint(h, reinterpret_cast<HDC>(wp), r);
        return 0;
    }
    case WM_TIMER:
        if (wp == kRiseTimer) {
            if (GetTickCount64() - g.opened > kRiseMs + g.tiles.size() * kStaggerMs) {
                g.rising = false;
                KillTimer(h, kRiseTimer);
            }
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_SIZE:
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_MOUSEMOVE: {
        if (!g.tracking) {
            TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, h, 0};
            g.tracking = TrackMouseEvent(&track) != FALSE;
        }
        if (const Under now = under(h, lp); now.tile != g.hover || now.fact != g.over_fact) {
            g.hover = now.tile;
            g.over_fact = now.fact;
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g.tracking = false;
        g.hover.reset();
        g.over_fact.reset();
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN:
        SetFocus(h);
        return 0;
    case WM_LBUTTONUP:
        if (const Under at = under(h, lp); at.tile) {
            pick(h, g.tiles, *at.tile);
        } else if (at.fact) {
            pick(h, g.facts, *at.fact);
        }
        return 0;
    case WM_GETDLGCODE:
        return DLGC_WANTARROWS | DLGC_WANTCHARS;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    case WM_KEYDOWN: {
        RECT r{};
        GetClientRect(h, &r);
        const std::size_t columns = home_columns(logical(r.right));
        if (wp == VK_LEFT || wp == VK_RIGHT || wp == VK_UP || wp == VK_DOWN) {
            const HomeKey key = wp == VK_LEFT ? HomeKey::left : wp == VK_RIGHT ? HomeKey::right : wp == VK_UP ? HomeKey::up : HomeKey::down;
            g.focus = home_move(g.focus, key, columns, g.tiles.size());
        } else if ((wp == VK_RETURN || wp == VK_SPACE) && g.focus) {
            pick(h, g.tiles, *g.focus);
        } else {
            return DefWindowProcW(h, msg, wp, lp);
        }
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace

HWND create_home_view(HWND parent) {
    static constexpr wchar_t kClass[] = L"WinCppSettingsHome";
    WNDCLASSW wc = {};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClass;
    RegisterClassW(&wc);
    return CreateWindowExW(0, kClass, L"", WS_CHILD | WS_TABSTOP | WS_CLIPSIBLINGS, 0, 0, 0, 0, parent, nullptr, wc.hInstance, nullptr);
}

void set_tiles(HWND view, std::wstring heading, std::vector<Tile> tiles) {
    g.heading = std::move(heading);
    g.tiles = std::move(tiles);
    if (g.focus && *g.focus >= g.tiles.size()) {
        g.focus.reset();
    }
    InvalidateRect(view, nullptr, FALSE);
}

void set_facts(HWND view, std::vector<Tile> facts) {
    g.facts = std::move(facts);
    InvalidateRect(view, nullptr, FALSE);
}

void show_home(HWND view, bool on) {
    KillTimer(view, kRiseTimer);
    g.rising = on && motion_wanted();
    g.hover.reset();
    g.over_fact.reset();
    if (g.rising) {
        g.opened = GetTickCount64();
        SetTimer(view, kRiseTimer, 15, nullptr);
    }
    ShowWindow(view, on ? SW_SHOW : SW_HIDE);
    if (on) {
        InvalidateRect(view, nullptr, FALSE);
    }
}

} // namespace wincpp::settings
