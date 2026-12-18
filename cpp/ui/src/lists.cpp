// The list view (report mode) and the tree view, as the tools use them.
#include <wincpp/ui/ui.h>

#include <wincpp/files.h>

namespace wincpp::ui {

namespace {

HWND make_list(HWND parent, UINT id, std::span<const Column> columns, DWORD extra) {
    const HWND h = ctl(parent, WC_LISTVIEWW, L"", WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | extra, WS_EX_CLIENTEDGE, id);
    SendMessageW(h, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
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
