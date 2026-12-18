// wincpp-taskmgr: what runs and what it costs. Processes (one line per program) and Details (one per process),
// refreshed every second; search, sorting, end task, priority, open file location.
#include <algorithm>
#include <string>
#include <vector>

#include <wincpp/config.h>
#include <wincpp/processes.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>
#include <wincpp/ui/ui.h>

#include <shellapi.h>

#include "procs.h"
#include "system.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace tmg = wincpp::taskmgr;

namespace {

constexpr UINT kListId = 1, kSearchId = 2, kStatusId = 3, kTabFirst = 10;
enum Command : UINT { kEnd = 1001, kLocation, kElevate, kRefresh, kPriorityFirst = 1100 };
constexpr UINT_PTR kTimer = 1;

struct Priority {
    Text name;
    DWORD value;
};
constexpr Priority kPriorities[] = {{Text::tm_low, IDLE_PRIORITY_CLASS}, {Text::tm_below, BELOW_NORMAL_PRIORITY_CLASS}, {Text::tm_normal, NORMAL_PRIORITY_CLASS},
    {Text::tm_above, ABOVE_NORMAL_PRIORITY_CLASS}, {Text::tm_high, HIGH_PRIORITY_CLASS}};
constexpr tmg::Page kPages[] = {tmg::Page::processes, tmg::Page::details};

struct State {
    HWND main = nullptr, list = nullptr, search = nullptr, status = nullptr;
    HWND tabs[std::size(kPages)] = {};
    tmg::Page page = tmg::Page::processes;
    int sort_column = 1;
    bool descending = true;
    tmg::Tracker tracker;
    std::uint64_t last_ticks = 0;
    std::vector<tmg::Proc> procs;
    std::vector<tmg::Row> rows; // what the list shows; it asks for the cells
    wchar_t point = L'.';
};
State g;

/// The column titles are kept in English next to their widths; here they get the user's language.
std::wstring column_title(std::wstring_view name) {
    static constexpr std::pair<std::wstring_view, Text> kNames[] = {{L"Name", Text::tm_col_name}, {L"CPU", Text::tm_col_cpu}, {L"Memory", Text::tm_col_memory},
        {L"Disk", Text::tm_col_disk}, {L"Commit", Text::tm_col_commit}, {L"Threads", Text::tm_col_threads}, {L"Handles", Text::tm_col_handles}};
    for (const auto& [english, key] : kNames) {
        if (english == name) {
            return std::wstring(t(key));
        }
    }
    return std::wstring(name); // PID
}

std::wstring selected_key() {
    const auto row = selected_row(g.list);
    return row && *row < g.rows.size() ? g.rows[*row].key : std::wstring();
}

/// Moves the selection to the row with this key without scrolling: the table re-sorts every second.
void keep_selection(const std::wstring& key) {
    LVITEMW item = {};
    item.stateMask = LVIS_SELECTED | LVIS_FOCUSED;
    SendMessageW(g.list, LVM_SETITEMSTATE, static_cast<WPARAM>(-1), reinterpret_cast<LPARAM>(&item));
    if (key.empty()) {
        return;
    }
    for (std::size_t i = 0; i < g.rows.size(); ++i) {
        if (g.rows[i].key == key) {
            item.state = LVIS_SELECTED | LVIS_FOCUSED;
            SendMessageW(g.list, LVM_SETITEMSTATE, i, reinterpret_cast<LPARAM>(&item));
            return;
        }
    }
}

/// Builds the rows of the current page from the processes at hand.
void show() {
    const std::wstring key = selected_key();
    std::vector<tmg::Row> rows = g.page == tmg::Page::processes ? tmg::process_rows(g.procs, g.point) : tmg::detail_rows(g.procs, g.point);
    tmg::filter_rows(rows, tmg::lower(text(g.search)));
    tmg::sort_rows(rows, static_cast<std::size_t>(g.sort_column), g.descending);
    g.rows = std::move(rows);
    set_row_count(g.list, g.rows.size());
    keep_selection(key);
}

void refresh() {
    const std::uint64_t now = tmg::now_ticks();
    const std::vector<tmg::Sample> samples = tmg::snapshot();
    if (samples.empty()) {
        return; // keep what is shown
    }
    g.procs = g.tracker.update(samples, g.last_ticks == 0 ? 0 : now - g.last_ticks, tmg::core_count());
    g.last_ticks = now;
    float cpu = 0;
    for (const tmg::Proc& p : g.procs) {
        cpu += p.cpu;
    }
    const std::wstring status = tf<Text::tm_status>(std::to_wstring(g.procs.size()), tmg::format_cpu(std::min(cpu, 100.0F), g.point), std::to_wstring(tmg::memory_percent()));
    if (text(g.status) != status) {
        set_text(g.status, status);
    }
    show();
}

void set_columns() {
    while (SendMessageW(g.list, LVM_DELETECOLUMN, 0, 0)) {
    }
    int index = 0;
    for (const tmg::ColumnInfo& info : tmg::columns(g.page)) {
        std::wstring title = column_title(info.name);
        LVCOLUMNW c = {};
        c.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
        c.fmt = info.right ? LVCFMT_RIGHT : LVCFMT_LEFT;
        c.cx = px(info.width);
        c.pszText = title.data();
        SendMessageW(g.list, LVM_INSERTCOLUMNW, static_cast<WPARAM>(index++), reinterpret_cast<LPARAM>(&c));
    }
    show_sort(g.list, g.sort_column, g.descending);
}

void open_page(tmg::Page page) {
    g.page = page;
    std::tie(g.sort_column, g.descending) = tmg::default_sort(page);
    for (std::size_t i = 0; i < std::size(kPages); ++i) {
        set_active(g.tabs[i], kPages[i] == page);
    }
    g.rows.clear();
    set_row_count(g.list, 0);
    set_columns();
    show();
}

const tmg::Row* current() {
    const auto row = selected_row(g.list);
    if (!row || *row >= g.rows.size()) {
        info(g.main, t(Text::tm_select));
        return nullptr;
    }
    return &g.rows[*row];
}

const tmg::Proc* proc_of(std::uint32_t pid) {
    const auto found = std::find_if(g.procs.begin(), g.procs.end(), [&](const tmg::Proc& p) { return p.pid == pid; });
    return found == g.procs.end() ? nullptr : &*found;
}

void end_task() {
    const tmg::Row* chosen = current();
    if (chosen == nullptr) {
        return;
    }
    const tmg::Row row = *chosen; // the timer may rebuild the rows while a question is on screen
    for (const std::uint32_t pid : row.pids) {
        const tmg::Proc* p = proc_of(pid);
        if (p == nullptr || tmg::is_critical(p->name, pid)) {
            info(g.main, t(Text::tm_critical));
            return;
        }
    }
    const std::wstring ask = row.pids.size() > 1 ? tf<Text::tm_end_many>(row.cells[0], std::to_wstring(row.pids.size())) : tf<Text::tm_end_ask>(row.cells[0]);
    if (!confirm(g.main, ask)) {
        return;
    }
    unsigned long failed = ERROR_SUCCESS;
    for (const std::uint32_t pid : row.pids) {
        if (pid == GetCurrentProcessId()) {
            continue; // not from under itself
        }
        const unsigned long code = tmg::end_process(pid);
        if (code != ERROR_SUCCESS && code != ERROR_INVALID_PARAMETER) { // already gone is fine
            failed = code;
        }
    }
    if (failed != ERROR_SUCCESS) {
        os_error(g.main, row.cells[0], failed);
    }
    refresh();
}

void open_location() {
    const tmg::Row* row = current();
    if (row == nullptr || row->pids.empty()) {
        return;
    }
    const auto path = tmg::exe_path(row->pids[0]);
    if (!path || path->find(L'"') != std::wstring::npos) {
        info(g.main, t(Text::tm_no_path));
        return;
    }
    ShellExecuteW(g.main, L"open", L"explorer.exe", (L"/select,\"" + *path + L"\"").c_str(), nullptr, SW_SHOW);
}

void set_priority(DWORD value) {
    const tmg::Row* chosen = current();
    if (chosen == nullptr) {
        return;
    }
    const tmg::Row row = *chosen;
    unsigned long failed = ERROR_SUCCESS;
    for (const std::uint32_t pid : row.pids) {
        if (const unsigned long code = tmg::set_priority(pid, value); code != ERROR_SUCCESS) {
            failed = code;
        }
    }
    if (failed != ERROR_SUCCESS) {
        os_error(g.main, row.cells[0], failed);
    }
}

void create(HWND h) {
    g.main = h;
    g.point = tmg::decimal_point();
    const Text tab_names[] = {Text::tm_processes, Text::tm_details};
    for (std::size_t i = 0; i < std::size(kPages); ++i) {
        g.tabs[i] = ctl(h, L"BUTTON", t(tab_names[i]), WS_TABSTOP, 0, kTabFirst + static_cast<UINT>(i));
        set_kind(g.tabs[i], Kind::page);
    }
    g.search = ctl(h, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, kSearchId);
    SendMessageW(g.search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(std::wstring(t(Text::tm_search)).c_str()));
    g.list = virtual_list(h, kListId, {});
    g.status = ctl(h, L"STATIC", L"", SS_NOPREFIX | SS_CENTERIMAGE, 0, kStatusId);
    std::vector<MenuItem> items = {{kEnd, std::wstring(t(Text::tm_end)) + L"\tDel"}, {kLocation, std::wstring(t(Text::tm_location))}, {0, L""}};
    for (std::size_t i = 0; i < std::size(kPriorities); ++i) {
        items.push_back({kPriorityFirst + static_cast<UINT>(i), tf<Text::tm_priority>(std::wstring(t(kPriorities[i].name)))});
    }
    items.push_back({0, L""});
    items.push_back({kRefresh, std::wstring(t(Text::tm_refresh)) + L"\tF5"});
    items.push_back({kElevate, std::wstring(t(Text::tm_elevate))});
    const Menu menus[] = {{std::wstring(t(Text::tm_process)), std::move(items)}};
    set_menu(h, menus);
    open_page(tmg::Page::processes);
    refresh();
    SetTimer(h, kTimer, 1000, nullptr);
}

void command(HWND h, UINT id, UINT code, bool from_control) {
    if (from_control) {
        if (id == kSearchId && code == EN_CHANGE) {
            show();
        } else if (id >= kTabFirst && id < kTabFirst + std::size(kPages) && code == BN_CLICKED) {
            open_page(kPages[id - kTabFirst]);
        }
        return;
    }
    if (id >= kPriorityFirst && id < kPriorityFirst + std::size(kPriorities)) {
        set_priority(kPriorities[id - kPriorityFirst].value);
        return;
    }
    switch (id) {
    case kEnd: end_task(); break;
    case kLocation: open_location(); break;
    case kRefresh: refresh(); break;
    case kElevate:
        if (relaunch_elevated(L"")) {
            DestroyWindow(h);
        }
        break;
    default: break;
    }
}

LRESULT notify(LPARAM lp) {
    const auto* n = reinterpret_cast<const NMHDR*>(lp);
    if (n->idFrom != kListId) {
        return 0;
    }
    if (n->code == LVN_GETDISPINFOW) {
        auto* info = reinterpret_cast<NMLVDISPINFOW*>(lp);
        const auto row = static_cast<std::size_t>(info->item.iItem), column = static_cast<std::size_t>(info->item.iSubItem);
        if ((info->item.mask & LVIF_TEXT) != 0 && row < g.rows.size() && column < g.rows[row].cells.size()) {
            // the rows change only on this thread, between messages, so the pointer lives long enough
            info->item.pszText = const_cast<wchar_t*>(g.rows[row].cells[column].c_str());
        }
    } else if (n->code == LVN_COLUMNCLICK) {
        const int column = reinterpret_cast<const NMLISTVIEW*>(lp)->iSubItem;
        // the same column again turns the order; a new one starts with names A to Z and numbers largest first
        g.descending = column == g.sort_column ? !g.descending : column != 0;
        g.sort_column = column;
        show_sort(g.list, g.sort_column, g.descending);
        show();
    } else if (n->code == LVN_KEYDOWN && reinterpret_cast<const NMLVKEYDOWN*>(lp)->wVKey == VK_DELETE) {
        end_task();
    }
    return 0;
}

LRESULT CALLBACK window_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        create(h);
        return 0;
    case WM_SIZE: {
        const SIZE c = client(h);
        const int width = static_cast<int>(c.cx), height = static_cast<int>(c.cy);
        const int top = px(36), bottom = px(26), tab = px(130);
        for (std::size_t i = 0; i < std::size(kPages); ++i) {
            place(g.tabs[i], px(4) + static_cast<int>(i) * tab, px(2), tab - px(4), top - px(4));
        }
        const int search = std::min(px(260), std::max(width - static_cast<int>(std::size(kPages)) * tab - px(16), px(60)));
        place(g.search, width - search - px(6), px(6), search, px(24));
        place(g.list, 0, top, width, height - top - bottom);
        place(g.status, px(8), height - bottom, width - px(16), bottom);
        return 0;
    }
    case WM_SETFOCUS:
        SetFocus(g.list);
        return 0;
    case WM_TIMER:
        if (wp == kTimer && !IsIconic(h)) {
            refresh();
        }
        return 0;
    case WM_NOTIFY:
        return notify(lp);
    case WM_COMMAND:
        command(h, LOWORD(wp), HIWORD(wp), lp != 0);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) {
    apply_configured_language();
    const HWND main = window(L"WinCppTaskManager", t(Text::tm_title), 860, 600, window_proc);
    const Key keys[] = {{false, VK_F5, kRefresh}};
    return run(main, keys);
}
