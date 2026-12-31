// The list view (report mode) and the tree view, as the tools use them.
#include <wincpp/ui/ui.h>

#include <wincpp/files.h>

#include <algorithm>

namespace wincpp::ui {

namespace {

/// How high a row of `list` is (it may not exist yet): higher in the Windows 11 look, and never lower than its icons.
UINT row_height(HWND list) {
    TEXTMETRICW metrics = {};
    if (const HDC screen = GetDC(nullptr); screen != nullptr) {
        const auto font = list != nullptr ? reinterpret_cast<HFONT>(SendMessageW(list, WM_GETFONT, 0, 0)) : nullptr;
        const HGDIOBJ before = SelectObject(screen, font != nullptr ? font : ui_font());
        GetTextMetricsW(screen, &metrics);
        SelectObject(screen, before);
        ReleaseDC(nullptr, screen);
    }
    int height = std::max(static_cast<int>(metrics.tmHeight) + px(4), is_fluent(current_style()) ? px(32) : px(18));
    if (const auto icons = list != nullptr ? reinterpret_cast<HIMAGELIST>(SendMessageW(list, LVM_GETIMAGELIST, LVSIL_SMALL, 0)) : nullptr; icons != nullptr) {
        int w = 0, h = 0;
        if (ImageList_GetIconSize(icons, &w, &h)) {
            height = std::max(height, h + px(is_fluent(current_style()) ? 8 : 2));
        }
    }
    return static_cast<UINT>(height);
}

constexpr wchar_t kHotProp[] = L"wincpp-hot"; // the row under the pointer, plus one

int hot_row(HWND list) {
    return static_cast<int>(reinterpret_cast<INT_PTR>(GetPropW(list, kHotProp))) - 1;
}

void set_hot(HWND list, int row) {
    const int before = hot_row(list);
    if (before == row) {
        return;
    }
    SetPropW(list, kHotProp, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(row + 1)));
    for (const int changed : {before, row}) {
        if (changed >= 0) {
            SendMessageW(list, LVM_REDRAWITEMS, static_cast<WPARAM>(changed), static_cast<LPARAM>(changed));
        }
    }
    if ((GetWindowLongPtrW(list, GWL_STYLE) & LVS_TYPEMASK) != LVS_REPORT) {
        InvalidateRect(list, nullptr, FALSE); // the mark of an icon is larger than what the list takes for the icon
    }
}

/// Under its last row the list draws a line at every column's end (the theme of Explorer does that). The room there
/// is painted in the list's colour and taken out of what the list still has to draw.
void clear_under_rows(HWND list) {
    RECT all = {}, last = {};
    GetClientRect(list, &all);
    LONG top = 0;
    if (const HWND header = reinterpret_cast<HWND>(SendMessageW(list, LVM_GETHEADER, 0, 0)); header != nullptr && IsWindowVisible(header) != FALSE) {
        RECT head = {};
        GetWindowRect(header, &head);
        top = head.bottom - head.top;
    }
    const auto count = static_cast<int>(SendMessageW(list, LVM_GETITEMCOUNT, 0, 0));
    last.left = LVIR_BOUNDS;
    if (count > 0 && SendMessageW(list, LVM_GETITEMRECT, static_cast<WPARAM>(count - 1), reinterpret_cast<LPARAM>(&last))) {
        top = std::max(top, last.bottom);
    }
    const RECT under{all.left, top, all.right, all.bottom};
    if (under.bottom <= under.top) {
        return;
    }
    if (const HDC dc = GetDC(list); dc != nullptr) {
        const auto back = static_cast<Colour>(SendMessageW(list, LVM_GETBKCOLOR, 0, 0));
        fill(dc, under, back == CLR_NONE ? palette().bg : back);
        ReleaseDC(list, dc);
    }
    ValidateRect(list, &under);
}

/// On the list: the row under the pointer is marked, as Windows 11 does it.
LRESULT CALLBACK hot_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    switch (msg) {
    case WM_PAINT:
        if (is_fluent(current_style()) && (GetWindowLongPtrW(h, GWL_STYLE) & LVS_TYPEMASK) == LVS_REPORT) {
            clear_under_rows(h);
        }
        break;
    case WM_MOUSEMOVE: {
        LVHITTESTINFO hit = {};
        hit.pt = {static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
        set_hot(h, is_fluent(current_style()) ? static_cast<int>(SendMessageW(h, LVM_HITTEST, 0, reinterpret_cast<LPARAM>(&hit))) : -1);
        TRACKMOUSEEVENT track = {sizeof(track), TME_LEAVE, h, 0};
        TrackMouseEvent(&track);
        break;
    }
    case WM_MOUSELEAVE:
    case WM_MOUSEWHEEL:
    case WM_VSCROLL:
        set_hot(h, -1); // after a scroll another row lies under the pointer: the next move finds it
        break;
    case WM_NCDESTROY:
        RemovePropW(h, kHotProp);
        RemoveWindowSubclass(h, hot_proc, 8);
        break;
    default:
        break;
    }
    return DefSubclassProc(h, msg, wp, lp);
}

/// One row, drawn by us: the list view's own rows cannot be made higher, and its mark of the chosen row is
/// Windows' own. Every column's text, the icon of the first, and the mark in the style. A row with LVIS_CUT is pale.
void draw_row(const DRAWITEMSTRUCT& d) {
    const HWND list = d.hwndItem;
    const Palette& p = palette();
    const bool fluent = is_fluent(current_style());
    const auto back = static_cast<Colour>(SendMessageW(list, LVM_GETBKCOLOR, 0, 0));
    const Colour ground = back == CLR_NONE ? p.bg : back;
    const RECT row = d.rcItem;
    fill(d.hDC, row, ground);
    list_mark(d.hDC, list, static_cast<int>(d.itemID), fluent ? RECT{row.left + px(4), row.top + 1, row.right - px(4), row.bottom - 1} : row, (d.itemState & ODS_SELECTED) != 0, true);
    const auto set_colour = static_cast<Colour>(SendMessageW(list, LVM_GETTEXTCOLOR, 0, 0));
    const bool pale = (SendMessageW(list, LVM_GETITEMSTATE, d.itemID, LVIS_CUT) & LVIS_CUT) != 0;
    const Colour full = set_colour == CLR_DEFAULT ? p.text : set_colour, text_colour = pale ? mix(full, ground, 0.5F) : full;
    const HGDIOBJ before = SelectObject(d.hDC, reinterpret_cast<HFONT>(SendMessageW(list, WM_GETFONT, 0, 0)));
    const HWND header = reinterpret_cast<HWND>(SendMessageW(list, LVM_GETHEADER, 0, 0));
    const int columns = std::max(static_cast<int>(SendMessageW(header, HDM_GETITEMCOUNT, 0, 0)), 1);
    const int item = static_cast<int>(d.itemID), side = px(6), shift = fluent ? px(6) : 0; // the rounded mark starts a little inside
    for (int column = 0; column < columns; ++column) {
        RECT cell = {};
        cell.top = column;
        cell.left = column == 0 ? LVIR_LABEL : LVIR_BOUNDS;
        if (!SendMessageW(list, LVM_GETSUBITEMRECT, static_cast<WPARAM>(item), reinterpret_cast<LPARAM>(&cell))) {
            continue;
        }
        if (column == 0) {
            LVITEMW facts = {};
            facts.mask = LVIF_IMAGE;
            facts.iItem = item;
            const auto icons = reinterpret_cast<HIMAGELIST>(SendMessageW(list, LVM_GETIMAGELIST, LVSIL_SMALL, 0));
            RECT place = {};
            place.left = LVIR_ICON;
            int w = 0, h = 0;
            if (icons != nullptr && ImageList_GetIconSize(icons, &w, &h) && SendMessageW(list, LVM_GETITEMW, 0, reinterpret_cast<LPARAM>(&facts)) && facts.iImage >= 0
                && SendMessageW(list, LVM_GETSUBITEMRECT, static_cast<WPARAM>(item), reinterpret_cast<LPARAM>(&place))) {
                ImageList_DrawEx(icons, facts.iImage, d.hDC, place.left + shift, (row.top + row.bottom - h) / 2, 0, 0, CLR_NONE, CLR_NONE, static_cast<UINT>(pale ? ILD_TRANSPARENT | ILD_BLEND50 : ILD_TRANSPARENT));
            }
            cell.left += shift;
        }
        wchar_t words[520] = {};
        LVITEMW get = {};
        get.iSubItem = column;
        get.pszText = words;
        get.cchTextMax = static_cast<int>(std::size(words));
        const auto length = static_cast<std::size_t>(SendMessageW(list, LVM_GETITEMTEXTW, static_cast<WPARAM>(item), reinterpret_cast<LPARAM>(&get)));
        LVCOLUMNW shape = {};
        shape.mask = LVCF_FMT;
        SendMessageW(list, LVM_GETCOLUMNW, static_cast<WPARAM>(column), reinterpret_cast<LPARAM>(&shape));
        const UINT align = (shape.fmt & LVCFMT_JUSTIFYMASK) == LVCFMT_RIGHT ? DT_RIGHT : (shape.fmt & LVCFMT_JUSTIFYMASK) == LVCFMT_CENTER ? DT_CENTER : DT_LEFT;
        const RECT inside{cell.left + (column == 0 ? px(2) : side), row.top, cell.right - side - (column == columns - 1 ? shift : 0), row.bottom};
        if (inside.right > inside.left) {
            label(d.hDC, std::wstring_view(get.pszText != nullptr ? get.pszText : words, std::min(length, std::size(words) - 1)), inside,
                text_colour, align | DT_NOPREFIX | DT_END_ELLIPSIS);
        }
    }
    SelectObject(d.hDC, before);
}

/// On the window a list stands in: the list asks it how high a row is and to draw each one.
LRESULT CALLBACK rows_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_MEASUREITEM) {
        if (auto* m = reinterpret_cast<MEASUREITEMSTRUCT*>(lp); m != nullptr && m->CtlType == ODT_LISTVIEW) {
            m->itemHeight = row_height(GetDlgItem(h, static_cast<int>(m->CtlID)));
            return TRUE;
        }
    } else if (msg == WM_DRAWITEM) {
        if (const auto* d = reinterpret_cast<const DRAWITEMSTRUCT*>(lp); d != nullptr && d->CtlType == ODT_LISTVIEW) {
            draw_row(*d);
            return TRUE;
        }
    }
    return DefSubclassProc(h, msg, wp, lp);
}

HWND make_list(HWND parent, UINT id, std::span<const Column> columns, DWORD extra) {
    SetWindowSubclass(parent, rows_proc, 7, 0); // before the list is made: it asks for its row height at once
    const HWND h = ctl(parent, WC_LISTVIEWW, L"", WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_OWNERDRAWFIXED | extra, WS_EX_CLIENTEDGE, id);
    SendMessageW(h, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    SetWindowSubclass(h, hot_proc, 8, 0);
    int index = 0;
    for (const Column& column : columns) {
        std::wstring name = column.name;
        LVCOLUMNW c = {};
        c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
        c.fmt = column.right ? LVCFMT_RIGHT : LVCFMT_LEFT; // the first column is always left: the list view insists
        c.cx = px(column.width);
        c.pszText = name.data();
        SendMessageW(h, LVM_INSERTCOLUMNW, static_cast<WPARAM>(index++), reinterpret_cast<LPARAM>(&c));
    }
    return h;
}

} // namespace

void list_mark(HDC dc, HWND list, int item, const RECT& where, bool chosen, bool bar) {
    const Palette& p = palette();
    const bool fluent = is_fluent(current_style()), focused = GetFocus() == list;
    const auto back = static_cast<Colour>(SendMessageW(list, LVM_GETBKCOLOR, 0, 0));
    const Colour ground = back == CLR_NONE ? p.bg : back;
    if (chosen && !fluent) {
        fill(dc, where, focused ? p.active : p.hover);
    } else if (chosen) {
        round_rect(dc, where, px(8), mix(ground, p.text, focused ? 0.1F : 0.06F));
        if (bar) {
            const int middle = (where.top + where.bottom) / 2;
            round_rect(dc, RECT{where.left, middle - px(8), where.left + px(3), middle + px(8)}, px(3), p.accent);
        }
    } else if (fluent && hot_row(list) == item) {
        round_rect(dc, where, px(8), mix(ground, p.text, 0.045F));
    }
}

HWND list(HWND parent, UINT id, std::span<const Column> columns) {
    return make_list(parent, id, columns, 0);
}

HWND virtual_list(HWND parent, UINT id, std::span<const Column> columns) {
    return make_list(parent, id, columns, LVS_OWNERDATA);
}

void set_row_count(HWND h, std::size_t rows) {
    SendMessageW(h, LVM_SETITEMCOUNT, rows, LVSICF_NOINVALIDATEALL | LVSICF_NOSCROLL);
    InvalidateRect(h, nullptr, FALSE);
}

void show_sort(HWND h, int column, bool descending) {
    const HWND header = reinterpret_cast<HWND>(SendMessageW(h, LVM_GETHEADER, 0, 0));
    const int count = static_cast<int>(SendMessageW(header, HDM_GETITEMCOUNT, 0, 0));
    for (int i = 0; i < count; ++i) {
        HDITEMW item = {};
        item.mask = HDI_FORMAT;
        if (SendMessageW(header, HDM_GETITEMW, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&item))) {
            item.fmt &= ~(HDF_SORTUP | HDF_SORTDOWN);
            if (i == column) {
                item.fmt |= descending ? HDF_SORTDOWN : HDF_SORTUP;
            }
            SendMessageW(header, HDM_SETITEMW, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(&item));
        }
    }
}

void add_row(HWND h, std::span<const std::wstring> cells) {
    const int at = static_cast<int>(SendMessageW(h, LVM_GETITEMCOUNT, 0, 0));
    int column = 0;
    for (const std::wstring& cell : cells) {
        std::wstring text_copy = cell;
        LVITEMW item = {};
        item.mask = LVIF_TEXT;
        item.iItem = at;
        item.iSubItem = column;
        item.pszText = text_copy.data();
        SendMessageW(h, column == 0 ? LVM_INSERTITEMW : LVM_SETITEMW, 0, reinterpret_cast<LPARAM>(&item));
        ++column;
    }
}

void clear_list(HWND h) {
    SendMessageW(h, LVM_DELETEALLITEMS, 0, 0);
}

std::optional<std::size_t> selected_row(HWND h) {
    const LRESULT i = SendMessageW(h, LVM_GETNEXTITEM, static_cast<WPARAM>(-1), LVNI_SELECTED);
    return i >= 0 ? std::optional(static_cast<std::size_t>(i)) : std::nullopt;
}

void select_row(HWND h, std::size_t row) {
    LVITEMW state = {};
    state.state = state.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
    SendMessageW(h, LVM_SETITEMSTATE, row, reinterpret_cast<LPARAM>(&state));
    SendMessageW(h, LVM_ENSUREVISIBLE, row, FALSE);
}

HWND tree(HWND parent, UINT id) {
    return ctl(parent, WC_TREEVIEWW, L"", WS_TABSTOP | TVS_HASBUTTONS | TVS_HASLINES | TVS_LINESATROOT | TVS_SHOWSELALWAYS, WS_EX_CLIENTEDGE, id);
}

HTREEITEM add_node(HWND h, HTREEITEM parent, std::wstring_view label_text, LPARAM param, bool has_children) {
    std::wstring name(label_text);
    TVINSERTSTRUCTW insert = {};
    insert.hParent = parent == nullptr ? TVI_ROOT : parent;
    insert.hInsertAfter = TVI_LAST;
    insert.item.mask = TVIF_TEXT | TVIF_PARAM | TVIF_CHILDREN;
    insert.item.pszText = name.data();
    insert.item.lParam = param;
    insert.item.cChildren = has_children ? 1 : 0;
    return reinterpret_cast<HTREEITEM>(SendMessageW(h, TVM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&insert)));
}

HTREEITEM tree_next(HWND h, UINT relation, HTREEITEM item) {
    return reinterpret_cast<HTREEITEM>(SendMessageW(h, TVM_GETNEXTITEM, relation, reinterpret_cast<LPARAM>(item)));
}

std::wstring node_text(HWND h, HTREEITEM item) {
    wchar_t buffer[260] = {};
    TVITEMW query = {};
    query.mask = TVIF_TEXT;
    query.hItem = item;
    query.pszText = buffer;
    query.cchTextMax = static_cast<int>(std::size(buffer));
    if (item == nullptr || !SendMessageW(h, TVM_GETITEMW, 0, reinterpret_cast<LPARAM>(&query))) {
        return {};
    }
    buffer[std::size(buffer) - 1] = L'\0';
    return query.pszText != nullptr ? std::wstring(query.pszText) : std::wstring();
}

void set_node_text(HWND h, HTREEITEM item, std::wstring_view label_text) {
    std::wstring name(label_text);
    TVITEMW change = {};
    change.mask = TVIF_TEXT;
    change.hItem = item;
    change.pszText = name.data();
    SendMessageW(h, TVM_SETITEMW, 0, reinterpret_cast<LPARAM>(&change));
}

std::optional<LPARAM> node_param(HWND h, HTREEITEM item) {
    TVITEMW query = {};
    query.mask = TVIF_PARAM;
    query.hItem = item;
    if (item == nullptr || !SendMessageW(h, TVM_GETITEMW, 0, reinterpret_cast<LPARAM>(&query))) {
        return std::nullopt;
    }
    return query.lParam;
}

void expand_node(HWND h, HTREEITEM item) {
    SendMessageW(h, TVM_EXPAND, TVE_EXPAND, reinterpret_cast<LPARAM>(item));
}

void os_error(HWND owner, std::wstring_view what, unsigned long code) {
    info(owner, io_error(what, code).message);
}

} // namespace wincpp::ui
