// wincpp-taskmgr: what runs and what it costs. Processes (one line per program), Details (one per process),
// Performance (a minute of graphs), App history (a line a minute), Startup, Users, Services. The process pages refresh every second; search and sorting work on every page.
#include <algorithm>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/processes.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>
#include <wincpp/ui/ui.h>

#include <shellapi.h>

#include "appinfo.h"
#include "autostart.h"
#include "perfview.h"
#include "procs.h"
#include "sampler.h"
#include "system.h"
#include "tables.h"
#include "usage.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace tmg = wincpp::taskmgr;

namespace {

constexpr UINT kListId = 1, kSearchId = 2, kStatusId = 3, kTabFirst = 10;
enum Command : UINT { kEnd = 1001, kLocation, kElevate, kRefresh, kStart, kStop, kEnable, kDisable, kPriorityFirst = 1100 };
constexpr UINT_PTR kTimer = 1;
constexpr UINT kInfoMessage = WM_APP + 1; // the worker has read descriptions and icons

struct Priority {
    Text name;
    DWORD value;
};
constexpr Priority kPriorities[] = {{Text::tm_low, IDLE_PRIORITY_CLASS}, {Text::tm_below, BELOW_NORMAL_PRIORITY_CLASS}, {Text::tm_normal, NORMAL_PRIORITY_CLASS},
    {Text::tm_above, ABOVE_NORMAL_PRIORITY_CLASS}, {Text::tm_high, HIGH_PRIORITY_CLASS}};
struct PageTab {
    tmg::Page page;
    Text name;
};
constexpr PageTab kPages[] = {{tmg::Page::processes, Text::tm_processes}, {tmg::Page::performance, Text::tm_performance}, {tmg::Page::history, Text::tm_history},
    {tmg::Page::startup, Text::tm_startup}, {tmg::Page::users, Text::tm_users}, {tmg::Page::details, Text::tm_details}, {tmg::Page::services, Text::tm_services}};

struct State {
    HWND main = nullptr, list = nullptr, search = nullptr, status = nullptr, perf = nullptr;
    std::unique_ptr<tmg::Sampler> sampler;
    std::unique_ptr<tmg::AppInfos> infos;
    HWND tabs[std::size(kPages)] = {};
    HIMAGELIST no_icons = nullptr;
    HMENU menus[std::size(kPages)] = {}; // one per page, built once; the window owns only the one it shows
    tmg::Page page = tmg::Page::processes;
    int sort_column = 1;
    bool descending = true;
    tmg::Tracker tracker;
    std::uint64_t last_ticks = 0;
    std::vector<tmg::Proc> procs;
    std::vector<tmg::Service> services;
    std::vector<tmg::StartupItem> startup;
    std::vector<tmg::Minute> minutes; // the App history log, oldest first
    tmg::MinuteMeter meter;
    std::optional<std::filesystem::path> log; // no value: the log is not written (no folder, or a file of a newer version)
    bool log_foreign = false;
    std::vector<tmg::Row> rows; // what the list shows; it asks for the cells
    tmg::Words words;
    wchar_t point = L'.';
};
State g;

bool process_page() {
    return g.page == tmg::Page::processes || g.page == tmg::Page::details;
}

/// The column titles are kept in English next to their widths; here they get the user's language.
std::wstring column_title(std::wstring_view name) {
    static constexpr std::pair<std::wstring_view, Text> kNames[] = {{L"Name", Text::tm_col_name}, {L"CPU", Text::tm_col_cpu}, {L"Memory", Text::tm_col_memory},
        {L"Disk", Text::tm_col_disk}, {L"Commit", Text::tm_col_commit}, {L"Threads", Text::tm_col_threads}, {L"Handles", Text::tm_col_handles},
        {L"Description", Text::tm_col_description}, {L"Status", Text::tm_col_status}, {L"Command", Text::tm_col_command}, {L"Source", Text::tm_col_source},
        {L"User", Text::tm_col_user}, {L"Processes", Text::tm_processes}, {L"Time", Text::tm_col_time}, {L"Busiest program", Text::tm_col_busiest}};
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

std::vector<tmg::Row> build_rows() {
    switch (g.page) {
    case tmg::Page::processes: return tmg::process_rows(g.procs, g.point);
    case tmg::Page::details: return tmg::detail_rows(g.procs, g.point);
    case tmg::Page::services: return tmg::service_rows(g.services, g.words);
    case tmg::Page::startup: return tmg::startup_rows(g.startup, g.words);
    case tmg::Page::users: return tmg::user_rows(g.procs, t(Text::tm_system_user), g.point);
    case tmg::Page::history: return tmg::history_rows(g.minutes, tmg::local_time_text, g.point);
    case tmg::Page::performance: break;
    }
    return {};
}

/// Reads the App history log. A file of a version this program does not know is left alone and not added to.
void load_log() {
    g.log = tmg::history_path();
    if (!g.log) {
        return;
    }
    const auto bytes = read_file(*g.log);
    if (!bytes) {
        g.log.reset(); // unreadable: do not write over it
        return;
    }
    const std::string content = bytes.value().value_or(std::string());
    auto minutes = tmg::read_log(content);
    if (!minutes) {
        g.log.reset();
        g.log_foreign = true;
        return;
    }
    g.minutes = std::move(*minutes);
    // a file that has outgrown a week by a day is cut back; one without the header (new or empty) gets it
    const auto lines = static_cast<std::size_t>(std::count(content.begin(), content.end(), '\n'));
    if (lines > tmg::kLogLimit + 1440) {
        (void)write_file_atomic(*g.log, tmg::write_log(g.minutes));
    } else if (content.empty()) {
        (void)tmg::append_text(*g.log, tmg::kLogHeader);
    }
}

void show();

/// A second more for the App history; every sixtieth makes a line.
void count_minute(float cpu) {
    auto minute = g.meter.add(cpu, static_cast<float>(tmg::memory_percent()), g.procs, tmg::unix_now());
    if (!minute) {
        return;
    }
    if (g.log) {
        (void)tmg::append_text(*g.log, tmg::log_line(*minute));
    }
    g.minutes.push_back(std::move(*minute));
    if (g.minutes.size() > tmg::kLogLimit) {
        g.minutes.erase(g.minutes.begin());
    }
    if (g.page == tmg::Page::history) {
        show();
    }
}

/// Builds the rows of the current page from the data at hand.
void show() {
    const std::wstring key = selected_key();
    std::vector<tmg::Row> rows = build_rows();
    tmg::filter_rows(rows, tmg::lower(text(g.search)));
    tmg::sort_rows(rows, static_cast<std::size_t>(g.sort_column), g.descending);
    g.rows = std::move(rows);
    set_row_count(g.list, g.rows.size());
    keep_selection(key);
}

/// Reads again what the current page shows. The processes are read on every page: their rates need each second.
void refresh(bool all) {
    const std::uint64_t now = tmg::now_ticks();
    const std::vector<tmg::Sample> samples = tmg::snapshot();
    if (!samples.empty()) {
        g.procs = g.tracker.update(samples, g.last_ticks == 0 ? 0 : now - g.last_ticks, tmg::core_count());
        if (g.infos) {
            g.infos->fill(g.procs);
        }
        g.last_ticks = now;
    }
    // the processor load of the whole machine, as the Performance page shows it; the processes' sum only without it
    float cpu = 0;
    if (g.sampler) {
        const tmg::PerfSample sample = g.sampler->sample();
        cpu = sample.cpu;
        tmg::perf_view_add(g.perf, sample); // every second on every page: the graphs open with a full minute
    } else {
        for (const tmg::Proc& p : g.procs) {
            cpu += p.cpu;
        }
    }
    const std::wstring status = tf<Text::tm_status>(std::to_wstring(g.procs.size()), tmg::format_cpu(std::min(cpu, 100.0F), g.point), std::to_wstring(tmg::memory_percent()));
    const bool notice = g.page == tmg::Page::history && g.log_foreign; // the status line says why the page is empty
    if (!notice && text(g.status) != status) {
        set_text(g.status, status);
    }
    if (!samples.empty()) {
        count_minute(cpu);
    }
    if (g.page == tmg::Page::performance) {
        return;
    }
    if (g.page == tmg::Page::services) {
        g.services = tmg::services();
    } else if (g.page == tmg::Page::startup && all) {
        g.startup = tmg::startup_items(); // only on request: it walks the registry and two folders
    }
    if (process_page() || g.page == tmg::Page::services || g.page == tmg::Page::users || all) {
        show();
    }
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

/// The menu holds what can be done on the page it belongs to.
HMENU page_menu(tmg::Page page) {
    const bool processes = page == tmg::Page::processes || page == tmg::Page::details;
    std::vector<MenuItem> items;
    const auto add = [&](UINT id, Text name, const wchar_t* key = L"") { items.push_back({id, std::wstring(t(name)) + key}); };
    if (processes) {
        add(kEnd, Text::tm_end, L"\tDel");
        add(kLocation, Text::tm_location);
        items.push_back({0, L""});
        for (std::size_t i = 0; i < std::size(kPriorities); ++i) {
            items.push_back({kPriorityFirst + static_cast<UINT>(i), tf<Text::tm_priority>(std::wstring(t(kPriorities[i].name)))});
        }
    } else if (page == tmg::Page::services) {
        add(kStart, Text::tm_start);
        add(kStop, Text::tm_stop);
    } else if (page == tmg::Page::startup) {
        add(kEnable, Text::tm_enable);
        add(kDisable, Text::tm_disable);
    }
    if (!items.empty()) {
        items.push_back({0, L""});
    }
    add(kRefresh, Text::tm_refresh, L"\tF5");
    add(kElevate, Text::tm_elevate);
    const Menu menus[] = {{std::wstring(t(Text::tm_action)), std::move(items)}};
    return make_menu(menus);
}

void open_page(tmg::Page page) {
    g.page = page;
    std::tie(g.sort_column, g.descending) = tmg::default_sort(page);
    for (std::size_t i = 0; i < std::size(kPages); ++i) {
        set_active(g.tabs[i], kPages[i].page == page);
    }
    g.rows.clear();
    set_row_count(g.list, 0);
    const bool table = page != tmg::Page::performance;
    // only the process pages have icons. The others get a list of 1 pixel: a list view that had icons once keeps
    // the gap for them when it is given none
    SendMessageW(g.list, LVM_SETIMAGELIST, LVSIL_SMALL, reinterpret_cast<LPARAM>(g.infos && process_page() ? g.infos->icons() : g.no_icons));
    ShowWindow(g.list, table ? SW_SHOW : SW_HIDE);
    ShowWindow(g.search, table ? SW_SHOW : SW_HIDE);
    ShowWindow(g.perf, table ? SW_HIDE : SW_SHOW);
    set_columns();
    if (page == tmg::Page::history && g.log_foreign) {
        set_text(g.status, t(Text::tm_history_foreign));
    }
    for (std::size_t i = 0; i < std::size(kPages); ++i) {
        if (kPages[i].page == page) {
            show_menu(g.main, g.menus[i]);
        }
    }
    refresh(true);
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

/// A change that Windows refused: without administrator rights that is the likely reason, and the menu has the cure.
void failed(std::wstring_view what, unsigned long code) {
    if (code == ERROR_ACCESS_DENIED && !is_elevated()) {
        info(g.main, t(Text::tm_need_admin));
    } else {
        os_error(g.main, what, code);
    }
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
    unsigned long error = ERROR_SUCCESS;
    for (const std::uint32_t pid : row.pids) {
        if (pid == GetCurrentProcessId()) {
            continue; // not from under itself
        }
        const unsigned long code = tmg::end_process(pid);
        if (code != ERROR_SUCCESS && code != ERROR_INVALID_PARAMETER) { // already gone is fine
            error = code;
        }
    }
    if (error != ERROR_SUCCESS) {
        failed(row.cells[0], error);
    }
    refresh(true);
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
    unsigned long error = ERROR_SUCCESS;
    for (const std::uint32_t pid : row.pids) {
        if (const unsigned long code = tmg::set_priority(pid, value); code != ERROR_SUCCESS) {
            error = code;
        }
    }
    if (error != ERROR_SUCCESS) {
        failed(row.cells[0], error);
    }
}

void control_service(bool start) {
    const tmg::Row* chosen = current();
    if (chosen == nullptr) {
        return;
    }
    const std::wstring name = chosen->key;
    if (!start && !confirm(g.main, tf<Text::tm_stop_ask>(name))) {
        return;
    }
    const unsigned long code = tmg::control_service(name, start);
    if (code != ERROR_SUCCESS && code != ERROR_SERVICE_ALREADY_RUNNING && code != ERROR_SERVICE_NOT_ACTIVE) {
        failed(name, code);
    }
    refresh(true);
}

void set_startup(bool enabled) {
    const tmg::Row* chosen = current();
    if (chosen == nullptr) {
        return;
    }
    const std::wstring key = chosen->key;
    const auto item = std::find_if(g.startup.begin(), g.startup.end(), [&](const tmg::StartupItem& i) { return tmg::startup_key(i) == key; });
    if (item == g.startup.end()) {
        return;
    }
    if (const unsigned long code = tmg::set_startup_enabled(*item, enabled); code != ERROR_SUCCESS) {
        failed(item->name, code);
    }
    refresh(true);
}

void create(HWND h) {
    g.main = h;
    g.point = tmg::decimal_point();
    g.words = {std::wstring(t(Text::tm_running)), std::wstring(t(Text::tm_stopped)), std::wstring(t(Text::tm_enabled)), std::wstring(t(Text::tm_disabled)),
        {std::wstring(t(Text::tm_src_run_user)), std::wstring(t(Text::tm_src_run_machine)), std::wstring(t(Text::tm_src_run_machine_32)),
            std::wstring(t(Text::tm_src_folder_user)), std::wstring(t(Text::tm_src_folder_machine))}};
    for (std::size_t i = 0; i < std::size(kPages); ++i) {
        g.tabs[i] = ctl(h, L"BUTTON", t(kPages[i].name), WS_TABSTOP, 0, kTabFirst + static_cast<UINT>(i));
        set_kind(g.tabs[i], Kind::page);
        g.menus[i] = page_menu(kPages[i].page);
    }
    g.search = ctl(h, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, kSearchId);
    SendMessageW(g.search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(std::wstring(t(Text::tm_search)).c_str()));
    g.list = virtual_list(h, kListId, {});
    g.status = ctl(h, L"STATIC", L"", SS_NOPREFIX | SS_CENTERIMAGE, 0, kStatusId);
    g.perf = tmg::create_perf_view(h, g.point);
    g.sampler = std::make_unique<tmg::Sampler>();
    g.infos = std::make_unique<tmg::AppInfos>(h, kInfoMessage);
    g.no_icons = ImageList_Create(1, 1, ILC_COLOR32, 1, 1);
    load_log();
    open_page(tmg::Page::processes);
    SetTimer(h, kTimer, 1000, nullptr);
}

void command(HWND h, UINT id, UINT code, bool from_control) {
    if (from_control) {
        if (id == kSearchId && code == EN_CHANGE) {
            if (g.page != tmg::Page::performance) {
                show();
            }
        } else if (id >= kTabFirst && id < kTabFirst + std::size(kPages) && code == BN_CLICKED) {
            open_page(kPages[id - kTabFirst].page);
        }
        return;
    }
    if (id >= kPriorityFirst && id < kPriorityFirst + std::size(kPriorities)) {
        if (process_page()) {
            set_priority(kPriorities[id - kPriorityFirst].value);
        }
        return;
    }
    // a command comes from the menu of its own page, but a late message must not act on another page
    switch (id) {
    case kEnd:
        if (process_page()) {
            end_task();
        }
        break;
    case kLocation:
        if (process_page()) {
            open_location();
        }
        break;
    case kStart:
    case kStop:
        if (g.page == tmg::Page::services) {
            control_service(id == kStart);
        }
        break;
    case kEnable:
    case kDisable:
        if (g.page == tmg::Page::startup) {
            set_startup(id == kEnable);
        }
        break;
    case kRefresh: refresh(true); break;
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
        if ((info->item.mask & LVIF_IMAGE) != 0 && column == 0 && row < g.rows.size() && g.infos && process_page()) {
            info->item.iImage = g.infos->icon(g.rows[row].icon);
        }
    } else if (n->code == LVN_COLUMNCLICK) {
        const int column = reinterpret_cast<const NMLISTVIEW*>(lp)->iSubItem;
        // the same column again turns the order; a new one starts with names A to Z and numbers largest first
        const auto info = tmg::columns(g.page);
        const bool numeric = static_cast<std::size_t>(column) < info.size() && info[static_cast<std::size_t>(column)].right;
        g.descending = column == g.sort_column ? !g.descending : numeric;
        g.sort_column = column;
        show_sort(g.list, g.sort_column, g.descending);
        show();
    } else if (n->code == LVN_KEYDOWN && reinterpret_cast<const NMLVKEYDOWN*>(lp)->wVKey == VK_DELETE && process_page()) {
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
        const int top = px(36), bottom = px(26), tab = px(112);
        for (std::size_t i = 0; i < std::size(kPages); ++i) {
            place(g.tabs[i], px(4) + static_cast<int>(i) * tab, px(2), tab - px(4), top - px(4));
        }
        const int search = std::min(px(260), std::max(width - static_cast<int>(std::size(kPages)) * tab - px(16), px(60)));
        place(g.search, width - search - px(6), px(6), search, px(24));
        place(g.list, 0, top, width, height - top - bottom);
        place(g.perf, 0, top, width, height - top - bottom);
        place(g.status, px(8), height - bottom, width - px(16), bottom);
        return 0;
    }
    case WM_SETFOCUS:
        SetFocus(g.page == tmg::Page::performance ? g.perf : g.list);
        return 0;
    case WM_TIMER:
        if (wp == kTimer) {
            refresh(false); // minimized too: the graphs and the App history go on
        }
        return 0;
    case kInfoMessage:
        if (g.infos && g.infos->collect() && process_page()) {
            g.infos->fill(g.procs); // the descriptions that came go into the processes at hand
            show();
        }
        return 0;
    case WM_NOTIFY:
        return notify(lp);
    case WM_COMMAND:
        command(h, LOWORD(wp), HIWORD(wp), lp != 0);
        return 0;
    case WM_DESTROY:
        g.infos.reset(); // stops the worker before the window it posts to is gone
        for (const HMENU menu : g.menus) {
            if (menu != GetMenu(h)) {
                DestroyMenu(menu); // the one in the window goes with it
            }
        }
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) {
    apply_configured_language();
    const HWND main = window(L"WinCppTaskManager", t(Text::tm_title), 1040, 640, window_proc);
    const Key keys[] = {{false, VK_F5, kRefresh}};
    return run(main, keys);
}
