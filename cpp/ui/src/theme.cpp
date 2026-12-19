// Paints every window in the style from the settings file, live. One subclass per top-level window, so the tools
// themselves know nothing about colours. Message boxes and file dialogs are Windows' own and stay so.
#include <wincpp/ui/ui.h>

#include <algorithm>

#include <dwmapi.h>
#include <richedit.h>
#include <uxtheme.h>

namespace wincpp::ui {

namespace {

constexpr wchar_t kKindProp[] = L"wincpp-kind", kActiveProp[] = L"wincpp-active", kStripProp[] = L"wincpp-strip";

wil::unique_hfont g_font;
wil::unique_hbrush g_brush;
Colour g_brush_colour = 0;
std::vector<std::wstring> g_menu_labels; // labels of the owner-drawn menu items, by item data

/// One brush for the colour in use: menus keep the handle. A style switch replaces it after the menus were given the new one.
HBRUSH brush() {
    const Colour colour = palette().bg;
    if (!g_brush || g_brush_colour != colour) {
        g_brush.reset(CreateSolidBrush(colour));
        g_brush_colour = colour;
    }
    return g_brush.get();
}

std::wstring class_of(HWND h) {
    wchar_t name[64] = {};
    const int n = GetClassNameW(h, name, static_cast<int>(std::size(name)));
    std::wstring out(name, static_cast<std::size_t>(n > 0 ? n : 0));
    for (wchar_t& c : out) {
        if (c >= L'A' && c <= L'Z') {
            c = static_cast<wchar_t>(c - L'A' + L'a');
        }
    }
    return out;
}

/// RichEdit takes its colours through messages of its own.
void colour_richedit(HWND edit) {
    const Palette& p = palette();
    SendMessageW(edit, EM_SETBKGNDCOLOR, 0, static_cast<LPARAM>(p.bg));
    CHARFORMATW format = {};
    format.cbSize = sizeof(format);
    format.dwMask = CFM_COLOR;
    format.crTextColor = p.text;
    const LRESULT dirty = SendMessageW(edit, EM_GETMODIFY, 0, 0); // recolouring is not an edit of the user's
    for (const WPARAM scope : {static_cast<WPARAM>(SCF_DEFAULT), static_cast<WPARAM>(SCF_ALL)}) {
        SendMessageW(edit, EM_SETCHARFORMAT, scope, reinterpret_cast<LPARAM>(&format));
    }
    SendMessageW(edit, EM_SETMODIFY, static_cast<WPARAM>(dirty), 0);
}

/// On the list view: its header reports custom draw to the list, not to the main window.
LRESULT CALLBACK header_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_NOTIFY && reinterpret_cast<const NMHDR*>(lp)->code == NM_CUSTOMDRAW) {
        const auto* c = reinterpret_cast<const NMCUSTOMDRAW*>(lp);
        const HWND header = c->hdr.hwndFrom;
        if (class_of(header) == L"sysheader32") {
            const Palette& p = palette();
            switch (c->dwDrawStage) {
            case CDDS_PREPAINT:
                return CDRF_NOTIFYITEMDRAW | CDRF_NOTIFYPOSTPAINT;
            case CDDS_POSTPAINT: {
                // the header paints its own background right of the last column: cover it afterwards
                RECT r = {};
                GetClientRect(header, &r);
                const LRESULT count = SendMessageW(header, HDM_GETITEMCOUNT, 0, 0);
                for (LRESULT i = 0; i < count; ++i) {
                    RECT item = {};
                    SendMessageW(header, HDM_GETITEMRECT, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&item));
                    r.left = std::max(r.left, item.right);
                }
                if (r.left < r.right) {
                    fill(c->hdc, r, p.bg);
                }
                break;
            }
            case CDDS_ITEMPREPAINT: {
                wchar_t title[128] = {};
                HDITEMW item = {};
                item.mask = HDI_TEXT;
                item.pszText = title;
                item.cchTextMax = static_cast<int>(std::size(title));
                SendMessageW(header, HDM_GETITEMW, c->dwItemSpec, reinterpret_cast<LPARAM>(&item));
                RECT r = c->rc;
                fill(c->hdc, r, p.bg);
                fill(c->hdc, RECT{r.right - 1, r.top, r.right, r.bottom}, p.line);
                fill(c->hdc, RECT{r.left, r.bottom - 1, r.right, r.bottom}, p.line);
                r.left += px(6);
                label(c->hdc, title, r, p.dim, DT_LEFT | DT_END_ELLIPSIS);
                return CDRF_SKIPDEFAULT;
            }
            default:
                break;
            }
        }
    }
    return DefSubclassProc(h, msg, wp, lp);
}

BOOL CALLBACK style_child(HWND h, LPARAM) {
    const Palette& p = palette();
    const std::wstring cls = class_of(h);
    const bool light = is_light(current_style());
    const wchar_t* theme = light ? L"Explorer" : (cls == L"edit" || cls == L"combobox" ? L"DarkMode_CFD" : L"DarkMode_Explorer");
    SetWindowTheme(h, theme, nullptr);
    if (cls == L"richedit50w") {
        colour_richedit(h);
    } else if (cls == L"syslistview32") {
        SendMessageW(h, LVM_SETBKCOLOR, 0, static_cast<LPARAM>(p.bg));
        SendMessageW(h, LVM_SETTEXTBKCOLOR, 0, static_cast<LPARAM>(p.bg));
        SendMessageW(h, LVM_SETTEXTCOLOR, 0, static_cast<LPARAM>(p.text));
        SetWindowSubclass(h, header_proc, 2, 0);
    } else if (cls == L"systreeview32") {
        SendMessageW(h, TVM_SETBKCOLOR, 0, static_cast<LPARAM>(p.bg));
        SendMessageW(h, TVM_SETTEXTCOLOR, 0, static_cast<LPARAM>(p.text));
    }
    return TRUE;
}

/// (Re)colours the window, its title bar, menu and controls.
void apply(HWND main) {
    const Palette& p = palette();
    // 20 dark title bar, 35 caption colour, 36 caption text (the last two are Windows 11 only, ignored elsewhere)
    const DWORD dark = is_light(current_style()) ? 0u : 1u;
    const DWORD caption = GetPropW(main, kStripProp) != nullptr ? strip_colour() : p.bg, caption_text = p.text;
    (void)DwmSetWindowAttribute(main, 20, &dark, sizeof(dark));
    (void)DwmSetWindowAttribute(main, 35, &caption, sizeof(caption));
    (void)DwmSetWindowAttribute(main, 36, &caption_text, sizeof(caption_text));
    EnumChildWindows(main, style_child, 0);
    if (const HMENU bar = GetMenu(main)) {
        MENUINFO info = {};
        info.cbSize = sizeof(info);
        info.fMask = MIM_BACKGROUND | MIM_APPLYTOSUBMENUS;
        info.hbrBack = brush();
        SetMenuInfo(bar, &info);
        DrawMenuBar(main);
    }
    RedrawWindow(main, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
}

struct FontSwap {
    HFONT old_font, new_font;
};

BOOL CALLBACK swap_font(HWND h, LPARAM lp) {
    const auto* swap = reinterpret_cast<const FontSwap*>(lp);
    if (reinterpret_cast<HFONT>(SendMessageW(h, WM_GETFONT, 0, 0)) == swap->old_font) {
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(swap->new_font), TRUE);
    }
    return TRUE;
}

void restyle(HWND main) {
    reload_settings();
    if (g_font) {
        wil::unique_hfont old = std::move(g_font);
        const FontSwap swap{old.get(), ui_font()};
        EnumChildWindows(main, swap_font, reinterpret_cast<LPARAM>(&swap));
    } // the old font is deleted here, after every control let go of it
    apply(main);
}

std::wstring menu_label(ULONG_PTR index) {
    return index < g_menu_labels.size() ? g_menu_labels[index] : std::wstring();
}

void draw_menu(const DRAWITEMSTRUCT& d) {
    const Palette& p = palette();
    const std::wstring item = menu_label(d.itemData);
    const bool hot = (d.itemState & (ODS_SELECTED | ODS_HOTLIGHT)) != 0;
    fill(d.hDC, d.rcItem, hot ? p.hover : p.bg);
    if (item.empty()) {
        const LONG mid = (d.rcItem.top + d.rcItem.bottom) / 2;
        fill(d.hDC, RECT{d.rcItem.left, mid, d.rcItem.right, mid + 1}, p.line);
        return;
    }
    const std::size_t tab = item.find(L'\t');
    const std::wstring_view name = std::wstring_view(item).substr(0, tab);
    const std::wstring_view key = tab == std::wstring::npos ? std::wstring_view() : std::wstring_view(item).substr(tab + 1);
    const RECT r{d.rcItem.left + px(8), d.rcItem.top, d.rcItem.right - px(8), d.rcItem.bottom};
    const auto old = wil::SelectObject(d.hDC, ui_font());
    label(d.hDC, name, r, p.text, DT_LEFT | DT_HIDEPREFIX);
    label(d.hDC, key, r, p.dim, DT_RIGHT | DT_NOPREFIX);
}

void measure_menu(HWND h, MEASUREITEMSTRUCT& m) {
    std::wstring item = menu_label(m.itemData);
    const bool separator = item.empty();
    if (const std::size_t tab = item.find(L'\t'); tab != std::wstring::npos) {
        item.replace(tab, 1, L"    ");
    }
    SIZE size = {};
    {
        const wil::unique_hdc_window dc(wil::window_dc(GetDC(h), h));
        const auto old = wil::SelectObject(dc.get(), ui_font());
        GetTextExtentPoint32W(dc.get(), item.c_str(), static_cast<int>(item.size()), &size);
    }
    m.itemWidth = static_cast<UINT>(size.cx + px(16));
    m.itemHeight = static_cast<UINT>(separator ? px(9) : size.cy + px(8));
}

/// Push buttons are drawn whole; other custom-draw notifications are left to the control.
std::optional<LRESULT> draw_button(const NMCUSTOMDRAW& c) {
    const HWND h = c.hdr.hwndFrom;
    if (c.dwDrawStage != CDDS_PREPAINT || class_of(h) != L"button") {
        return std::nullopt;
    }
    const LONG_PTR type = GetWindowLongPtrW(h, GWL_STYLE) & BS_TYPEMASK;
    if (type != BS_PUSHBUTTON && type != BS_DEFPUSHBUTTON) {
        return std::nullopt; // check boxes and radio buttons draw themselves
    }
    const Palette& p = palette();
    const auto kind = static_cast<Kind>(reinterpret_cast<INT_PTR>(GetPropW(h, kKindProp)));
    const bool pressed = (c.uItemState & CDIS_SELECTED) != 0;
    const float level = hover_level(h, (c.uItemState & CDIS_HOT) != 0);
    const bool active = GetPropW(h, kActiveProp) != nullptr;
    const int radius = is_square(current_style()) ? 0 : px(12);
    const std::wstring caption = text(h);
    const RECT rc = c.rc;
    const auto old = wil::SelectObject(c.hdc, reinterpret_cast<HFONT>(SendMessageW(h, WM_GETFONT, 0, 0)));
    switch (kind) {
    case Kind::page:
    case Kind::tab: {
        const Colour strip = strip_colour();
        fill(c.hdc, rc, strip);
        // the active tab runs on into the window below it
        if (active) {
            round_rect(c.hdc, RECT{rc.left, rc.top, rc.right, rc.bottom + radius}, radius, p.bg);
        } else if (level > 0.0f) {
            round_rect(c.hdc, RECT{rc.left, rc.top, rc.right, rc.bottom - px(4)}, radius, mix(strip, p.bg, level * 0.8f));
        }
        const Colour ink = active ? p.text : mix(p.dim, p.text, level);
        label(c.hdc, caption, RECT{rc.left + px(12), rc.top, rc.right - (kind == Kind::tab ? px(30) : px(12)), rc.bottom}, ink, DT_LEFT | DT_NOPREFIX | DT_END_ELLIPSIS);
        if (kind == Kind::tab && (active || level > 0.0f)) {
            glyph(c.hdc, L"\uE8BB", RECT{rc.right - px(30), rc.top, rc.right - px(8), rc.bottom}, p.dim, 7);
        }
        break;
    }
    case Kind::flat:
    case Kind::flat_strip: {
        const Colour base = kind == Kind::flat_strip ? strip_colour() : p.bg;
        fill(c.hdc, rc, base);
        const float t = pressed ? 1.0f : level;
        if (t > 0.0f || active) {
            round_rect(c.hdc, rc, radius, mix(base, p.hover, active ? 1.0f : t));
        }
        label(c.hdc, caption, rc, p.text, DT_CENTER | DT_NOPREFIX);
        break;
    }
    case Kind::accent: {
        fill(c.hdc, rc, p.bg);
        const Colour ink = ink_on(p.accent);
        round_rect(c.hdc, rc, radius, mix(p.accent, ink, pressed ? 0.25f : level * 0.14f));
        label(c.hdc, caption, rc, ink, DT_CENTER | DT_NOPREFIX);
        break;
    }
    default: {
        Colour border = (c.uItemState & CDIS_FOCUS) != 0 ? p.accent : p.line;
        if (level > 0.0f) {
            border = mix(border, p.accent, level * 0.6f);
        }
        fill(c.hdc, rc, p.bg);
        round_rect(c.hdc, rc, radius, pressed ? p.active : mix(p.bg, p.active, level), border);
        label(c.hdc, caption, rc, p.text, DT_CENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
        if (active) {
            fill(c.hdc, RECT{rc.left + px(8), rc.bottom - px(3), rc.right - px(8), rc.bottom - px(1)}, p.accent);
        }
        break;
    }
    }
    return CDRF_SKIPDEFAULT;
}

LRESULT CALLBACK window_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == settings_message() && msg != 0) {
        restyle(h);
        return 0;
    }
    switch (msg) {
    case WM_ERASEBKGND: {
        RECT r = {};
        GetClientRect(h, &r);
        FillRect(reinterpret_cast<HDC>(wp), &r, brush());
        return 1;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORBTN:
        SetTextColor(reinterpret_cast<HDC>(wp), palette().text);
        SetBkColor(reinterpret_cast<HDC>(wp), palette().bg);
        return reinterpret_cast<LRESULT>(brush());
    case WM_MEASUREITEM:
        if (auto* m = reinterpret_cast<MEASUREITEMSTRUCT*>(lp); m != nullptr && m->CtlType == ODT_MENU) {
            measure_menu(h, *m);
            return TRUE;
        }
        break;
    case WM_DRAWITEM:
        if (const auto* d = reinterpret_cast<const DRAWITEMSTRUCT*>(lp); d != nullptr && d->CtlType == ODT_MENU) {
            draw_menu(*d);
            return TRUE;
        }
        break;
    case WM_NOTIFY:
        if (const auto* n = reinterpret_cast<const NMHDR*>(lp); n != nullptr && n->code == NM_CUSTOMDRAW) {
            if (const auto done = draw_button(*reinterpret_cast<const NMCUSTOMDRAW*>(lp))) {
                return *done;
            }
        }
        break;
    case WM_NCDESTROY:
        RemoveWindowSubclass(h, window_proc, 1);
        break;
    default:
        break;
    }
    return DefSubclassProc(h, msg, wp, lp);
}

} // namespace

HFONT ui_font() {
    if (!g_font) {
        g_font = make_font(font_face(current_style()), 9);
    }
    return g_font.get();
}

Colour strip_colour() {
    return mix(palette().bg, 0, is_light(current_style()) ? 0.06f : 0.3f);
}

void hook_theme(HWND main) {
    SetWindowSubclass(main, window_proc, 1, 0);
}

void attach_theme(HWND main) {
    hook_theme(main);
    apply(main);
}

void strip_caption(HWND main) {
    SetPropW(main, kStripProp, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(1)));
}

void set_menu(HWND h, std::span<const Menu> menus) {
    show_menu(h, make_menu(menus));
}

void show_menu(HWND h, HMENU menu) {
    hook_theme(h);
    MENUINFO info = {};
    info.cbSize = sizeof(info);
    info.fMask = MIM_BACKGROUND | MIM_APPLYTOSUBMENUS;
    info.hbrBack = brush();
    SetMenuInfo(menu, &info); // a bar put in after the theme was attached would stay white
    SetMenu(h, menu);
    DrawMenuBar(h);
}

void popup(HMENU menu, HWND owner, int x, int y) {
    MENUINFO info = {};
    info.cbSize = sizeof(info);
    info.fMask = MIM_BACKGROUND | MIM_APPLYTOSUBMENUS;
    info.hbrBack = brush();
    SetMenuInfo(menu, &info);
    TrackPopupMenu(menu, TPM_LEFTALIGN | TPM_TOPALIGN, x, y, 0, owner, nullptr);
}

std::optional<std::size_t> pick(HWND owner, std::span<const std::wstring> items, std::optional<std::size_t> current, int x, int y) {
    hook_theme(owner);
    const std::size_t before = g_menu_labels.size();
    const wil::unique_hmenu menu(CreatePopupMenu());
    for (std::size_t i = 0; i < items.size(); ++i) {
        g_menu_labels.push_back((current == i ? L"\x2713  " : L"     ") + items[i]);
        AppendMenuW(menu.get(), MF_OWNERDRAW, static_cast<UINT_PTR>(i + 1), reinterpret_cast<LPCWSTR>(g_menu_labels.size() - 1));
    }
    MENUINFO info = {};
    info.cbSize = sizeof(info);
    info.fMask = MIM_BACKGROUND;
    info.hbrBack = brush();
    SetMenuInfo(menu.get(), &info);
    const int picked = TrackPopupMenu(menu.get(), TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RETURNCMD | TPM_NONOTIFY, x, y, 0, owner, nullptr);
    g_menu_labels.resize(before); // the menu is gone, and its labels with it
    return picked > 0 ? std::optional<std::size_t>(static_cast<std::size_t>(picked - 1)) : std::nullopt;
}

HMENU make_menu(std::span<const Menu> menus) {
    const auto remember = [](const std::wstring& item) {
        g_menu_labels.push_back(item);
        return reinterpret_cast<LPCWSTR>(g_menu_labels.size() - 1);
    };
    const HMENU bar = CreateMenu();
    for (const Menu& menu : menus) {
        const HMENU popup = CreatePopupMenu();
        for (const MenuItem& item : menu.items) {
            AppendMenuW(popup, MF_OWNERDRAW | (item.id == 0 ? MF_SEPARATOR : 0u), item.id, remember(item.id == 0 ? std::wstring() : item.label));
        }
        AppendMenuW(bar, MF_POPUP | MF_OWNERDRAW, reinterpret_cast<UINT_PTR>(popup), remember(menu.title));
    }
    return bar;
}

} // namespace wincpp::ui
