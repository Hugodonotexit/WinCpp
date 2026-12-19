// wincpp-taskmgr: what runs and what it costs. Processes (one line per program), Details (one per process),
// Performance (a minute of graphs), App history (a line a minute), Startup, Users, Services, Rules, and "What is slow" in plain words. It sits in the
// tray, where it goes on recording the history and applying the rules when its window is closed. The process pages refresh every second; search and sorting work on every page.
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
#include "hints.h"
#include "perfview.h"
#include "procs.h"
#include "procrules.h"
#include "sampler.h"
#include "system.h"
#include "tables.h"
#include "usage.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace tmg = wincpp::taskmgr;

namespace {

constexpr UINT kListId = 1, kSearchId = 2, kStatusId = 3, kTabFirst = 10;
enum Command : UINT {
    kEnd = 1001, kLocation, kElevate, kRefresh, kStart, kStop, kEnable, kDisable, kKeep, kRuleLower, kRuleNotify, kRuleToggle, kRuleRemove,
    kOpen, kQuit, kTrayOn, kTrayOff, kPriorityFirst = 1100
};
constexpr UINT_PTR kTimer = 1;
constexpr UINT kTrayMessage = WM_APP + 2; // the mouse on the tray icon
constexpr wchar_t kClass[] = L"WinCppTaskManager";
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
    {tmg::Page::startup, Text::tm_startup}, {tmg::Page::users, Text::tm_users}, {tmg::Page::details, Text::tm_details}, {tmg::Page::services, Text::tm_services},
    {tmg::Page::rules, Text::tm_rules}, {tmg::Page::slow, Text::tm_slow}};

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
    tmg::HintInput hint_input; // of the last second
    std::vector<tmg::Rule> rules;
    tmg::RuleEngine engine;
    std::optional<std::filesystem::path> rules_file; // no value: the rules are not saved (a file of a newer version)
    bool rules_dirty = false;                        // the counts of a rule changed since the file was written
    tmg::RuleWords rule_words;
    std::optional<bool> to_tray; // closing hides the window; no value: the user has not been asked yet
    HMENU tray_menus[2] = {};    // [1]: closing goes to the tray
    bool tray_icon = false;
    UINT show_message = 0, taskbar_message = 0;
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
        {L"User", Text::tm_col_user}, {L"Processes", Text::tm_processes}, {L"Time", Text::tm_col_time}, {L"Busiest program", Text::tm_col_busiest},
        {L"Program", Text::tm_col_program}, {L"Condition", Text::tm_col_condition}, {L"Action", Text::tm_action}, {L"Times acted", Text::tm_col_acted},
        {L"Finding", Text::tm_col_finding}};
    for (const auto& [english, key] : kNames) {
        if (english == name) {
            return std::wstring(t(key));
        }
    }
    return std::wstring(name); // PID, GPU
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

/// A hint as a sentence.
std::wstring hint_text(const tmg::Hint& hint) {
    const auto arg = [&](std::size_t i) { return i < hint.args.size() ? hint.args[i] : std::wstring(); };
    switch (hint.kind) {
    case tmg::Hint::Kind::cpu: return tf<Text::tm_hint_cpu>(arg(0), arg(1), arg(2));
    case tmg::Hint::Kind::cpu_full: return std::wstring(t(Text::tm_hint_cpu_full));
    case tmg::Hint::Kind::memory: return tf<Text::tm_hint_memory>(arg(0), arg(1));
    case tmg::Hint::Kind::disk: return tf<Text::tm_hint_disk>(arg(0), arg(1), arg(2));
    case tmg::Hint::Kind::disk_slow: return tf<Text::tm_hint_disk_slow>(arg(0), arg(1), arg(2));
    case tmg::Hint::Kind::gpu: return tf<Text::tm_hint_gpu>(arg(0), arg(1));
    case tmg::Hint::Kind::hung: return tf<Text::tm_hint_hung>(arg(0), arg(1));
    case tmg::Hint::Kind::fine: break;
    }
    return std::wstring(t(Text::tm_hint_fine));
}

std::vector<tmg::Row> hint_rows() {
    tmg::HintInput input = g.hint_input;
    input.hung = tmg::hung_windows();
    std::vector<tmg::Row> rows;
    std::size_t index = 0;
    for (const tmg::Hint& hint : tmg::hints(g.procs, input, g.point)) {
        tmg::Row row;
        row.key = std::to_wstring(index);
        row.cells = {hint_text(hint)};
        row.sort = {static_cast<double>(index++)}; // the order the findings come in
        rows.push_back(std::move(row));
    }
    return rows;
}

std::vector<tmg::Row> build_rows() {
    switch (g.page) {
    case tmg::Page::processes: return tmg::process_rows(g.procs, g.point);
    case tmg::Page::details: return tmg::detail_rows(g.procs, g.point);
    case tmg::Page::services: return tmg::service_rows(g.services, g.words);
    case tmg::Page::startup: return tmg::startup_rows(g.startup, g.words);
    case tmg::Page::users: return tmg::user_rows(g.procs, t(Text::tm_system_user), g.point);
    case tmg::Page::history: return tmg::history_rows(g.minutes, tmg::local_time_text, g.point);
    case tmg::Page::rules: return tmg::rule_rows(g.rules, g.rule_words);
    case tmg::Page::slow: return hint_rows();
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

// ---- tray ----

NOTIFYICONDATAW tray_data() {
    NOTIFYICONDATAW data = {};
    data.cbSize = sizeof(data);
    data.hWnd = g.main;
    data.uID = 1;
    return data;
}

void add_tray_icon() {
    NOTIFYICONDATAW data = tray_data();
    data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    data.uCallbackMessage = kTrayMessage;
    data.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcsncpy_s(data.szTip, std::wstring(t(Text::tm_title)).c_str(), _TRUNCATE);
    g.tray_icon = Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
}

/// A balloon from the tray icon: what a rule has done.
void tell(const std::wstring& text) {
    if (!g.tray_icon) {
        return;
    }
    NOTIFYICONDATAW data = tray_data();
    data.uFlags = NIF_INFO;
    data.dwInfoFlags = NIIF_INFO;
    wcsncpy_s(data.szInfoTitle, std::wstring(t(Text::tm_title)).c_str(), _TRUNCATE);
    wcsncpy_s(data.szInfo, text.c_str(), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &data);
}

void open_window() {
    ShowWindow(g.main, SW_SHOW);
    bring_forward(g.main);
}

void set_to_tray(bool on) {
    g.to_tray = on;
    auto config = load_config(config_path());
    if (config) { // a settings file of another version is left alone; the choice then holds until the program ends
        config.value().set("taskmgr", "tray", on ? "1" : "0");
        (void)save_config(config_path(), config.value());
    }
}

/// Closing the window: to the tray or out. The first time the user is asked which.
void close_window(HWND h) {
    if (!g.to_tray && g.tray_icon) {
        set_to_tray(confirm(h, t(Text::tm_tray_ask)));
    }
    if (g.to_tray.value_or(false) && g.tray_icon) {
        ShowWindow(h, SW_HIDE);
    } else {
        DestroyWindow(h);
    }
}

// ---- rules ----

void save_rules() {
    if (g.rules_file) {
        (void)write_file_atomic(*g.rules_file, tmg::write_rules(g.rules));
    }
    g.rules_dirty = false;
}

/// Reads the rules. A file of a version this program does not know is left alone: no rules, and none are saved.
void load_rules() {
    const std::filesystem::path file = config_path().parent_path() / L"taskmgr-rules.tsv";
    const auto bytes = read_file(file);
    if (!bytes) {
        return;
    }
    auto rules = tmg::read_rules(bytes.value().value_or(std::string()));
    if (rules) {
        g.rules = std::move(*rules);
        g.rules_file = file;
    }
}

/// Does what the rules ask for this second.
void apply_rules() {
    if (g.rules.empty()) {
        return;
    }
    bool acted = false;
    for (const tmg::Deed& deed : g.engine.step(g.rules, g.procs)) {
        if (deed.rule >= g.rules.size()) {
            continue;
        }
        tmg::Rule& rule = g.rules[deed.rule];
        const auto now = tmg::priority_of(deed.pid);
        switch (deed.kind) {
        case tmg::Deed::Kind::keep:
            if (now && *now != deed.priority && tmg::set_priority(deed.pid, deed.priority) == ERROR_SUCCESS) {
                ++rule.hits;
                acted = true;
            }
            break;
        case tmg::Deed::Kind::lower:
            // only downwards: a program already below normal or idle stays as it is
            if (now && (*now == NORMAL_PRIORITY_CLASS || *now == ABOVE_NORMAL_PRIORITY_CLASS || *now == HIGH_PRIORITY_CLASS) &&
                tmg::set_priority(deed.pid, deed.priority) == ERROR_SUCCESS) {
                ++rule.hits;
                acted = true;
                tell(tf<Text::tm_rule_lowered>(deed.name, std::to_wstring(deed.pid), std::to_wstring(static_cast<int>(rule.cpu))));
            }
            break;
        case tmg::Deed::Kind::notify:
            ++rule.hits;
            acted = true;
            tell(tf<Text::tm_rule_busy>(deed.name, std::to_wstring(deed.pid), std::to_wstring(static_cast<int>(rule.cpu)), std::to_wstring(rule.seconds)));
            break;
        }
    }
    if (acted) {
        g.rules_dirty = true;
        if (g.page == tmg::Page::rules) {
            show();
        }
    }
}

/// A second more for the App history; every sixtieth makes a line.
void count_minute(float cpu) {
    auto minute = g.meter.add(cpu, static_cast<float>(tmg::memory_percent()), g.procs, tmg::unix_now());
    if (!minute) {
        return;
    }
    if (g.log) {
        (void)tmg::append_text(*g.log, tmg::log_line(*minute));
    }
    if (g.rules_dirty) {
        save_rules(); // the counts, once a minute at most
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
    const tmg::PerfSample sample = g.sampler ? g.sampler->sample() : tmg::PerfSample();
    if (!samples.empty()) {
        g.procs = g.tracker.update(samples, g.last_ticks == 0 ? 0 : now - g.last_ticks, tmg::core_count());
        if (g.infos) {
            g.infos->fill(g.procs);
        }
        for (tmg::Proc& p : g.procs) {
            if (const auto gpu = sample.gpu_by_process.find(p.pid); gpu != sample.gpu_by_process.end()) {
                p.gpu = gpu->second;
            }
        }
        g.last_ticks = now;
    }
    // the processor load of the whole machine, as the Performance page shows it
    const float cpu = sample.cpu;
    tmg::perf_view_add(g.perf, sample); // every second on every page: the graphs open with a full minute
    g.hint_input = {};
    g.hint_input.cpu = cpu;
    g.hint_input.memory = static_cast<float>(tmg::memory_percent());
    for (const tmg::DiskUse& disk : sample.disks) {
        if (g.hint_input.disk.empty() || disk.active > g.hint_input.disk_active) {
            g.hint_input.disk = tf<Text::tm_perf_disk>(std::to_wstring(disk.number)) + (disk.letters.empty() ? std::wstring() : L" (" + disk.letters + L")");
            g.hint_input.disk_active = disk.active;
            g.hint_input.disk_bytes = disk.read + disk.write;
            g.hint_input.disk_response = disk.response_ms;
        }
    }
    const std::wstring status = tf<Text::tm_status>(std::to_wstring(g.procs.size()), tmg::format_cpu(std::min(cpu, 100.0F), g.point), std::to_wstring(tmg::memory_percent()));
    const bool notice = g.page == tmg::Page::history && g.log_foreign; // the status line says why the page is empty
    if (!notice && text(g.status) != status) {
        set_text(g.status, status);
    }
    if (!samples.empty()) {
        count_minute(cpu);
        apply_rules();
    }
    if (g.page == tmg::Page::performance) {
        return;
    }
    if (g.page == tmg::Page::services) {
        g.services = tmg::services();
    } else if (g.page == tmg::Page::startup && all) {
        g.startup = tmg::startup_items(); // only on request: it walks the registry and two folders
    }
    if (process_page() || g.page == tmg::Page::services || g.page == tmg::Page::users || g.page == tmg::Page::slow || all) {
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
        add(kKeep, Text::tm_keep);
    } else if (page == tmg::Page::services) {
        add(kStart, Text::tm_start);
        add(kStop, Text::tm_stop);
    } else if (page == tmg::Page::rules) {
        add(kRuleLower, Text::tm_rule_new);
        items.push_back({0, L""});
        add(kRuleToggle, Text::tm_rule_toggle);
        add(kRuleRemove, Text::tm_rule_remove);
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

/// The rule of the selected row on the Rules page.
std::optional<std::size_t> current_rule() {
    const tmg::Row* row = current();
    if (row == nullptr) {
        return std::nullopt;
    }
    std::size_t index = 0;
    for (const wchar_t c : row->key) {
        if (c < L'0' || c > L'9' || index > tmg::kMaxRules) {
            return std::nullopt;
        }
        index = index * 10 + static_cast<std::size_t>(c - L'0');
    }
    return index < g.rules.size() ? std::optional<std::size_t>(index) : std::nullopt;
}

void rules_changed() {
    g.engine.reset();
    save_rules();
    if (g.page == tmg::Page::rules) {
        show();
    }
}

/// The "New rule" dialog: program, what to do, the limit, and the priority to keep.
void new_rule(tmg::RuleAction action) {
    if (g.rules.size() >= tmg::kMaxRules) {
        return;
    }
    using F = Field;
    const tmg::Row* row = process_page() ? current() : nullptr;
    const tmg::Proc* selected = row != nullptr && !row->pids.empty() ? proc_of(row->pids[0]) : nullptr;
    std::vector<std::wstring> priorities;
    for (const Priority& priority : kPriorities) {
        priorities.emplace_back(t(priority.name));
    }
    Field fields[] = {
        {F::Kind::text, std::wstring(t(Text::tm_rule_f_program)), selected != nullptr ? selected->name : std::wstring(), {}, 0},
        {F::Kind::choice, std::wstring(t(Text::tm_rule_f_action)), {},
            {std::wstring(t(Text::tm_rule_lower)), std::wstring(t(Text::tm_rule_notify)), std::wstring(t(Text::tm_rule_f_keep))}, static_cast<std::size_t>(action)},
        {F::Kind::text, std::wstring(t(Text::tm_rule_f_cpu)), L"25", {}, 0},
        {F::Kind::text, std::wstring(t(Text::tm_rule_f_seconds)), L"60", {}, 0},
        {F::Kind::choice, std::wstring(t(Text::tm_rule_f_priority)), {}, priorities, 1},
    };
    if (!form(g.main, t(Text::tm_rule_title), fields)) {
        return;
    }
    const auto chosen = static_cast<tmg::RuleAction>(std::min<std::size_t>(fields[1].chosen, 2));
    const auto name = tmg::rule_process(fields[0].value, chosen != tmg::RuleAction::priority);
    if (!name || tmg::is_critical(*name, 1)) {
        info(g.main, t(Text::tm_rule_bad_name));
        return;
    }
    if (chosen == tmg::RuleAction::priority) {
        if (!tmg::keep_priority(g.rules, *name, tmg::kPriorityClasses[std::min<std::size_t>(fields[4].chosen, 4)])) {
            info(g.main, t(Text::tm_rule_cannot));
            return;
        }
        rules_changed();
        return;
    }
    const auto limit = tmg::parse_limit(fields[2].value + L" " + fields[3].value);
    if (!limit) {
        info(g.main, t(Text::tm_rule_bad_limit));
        return;
    }
    tmg::Rule rule;
    rule.process = *name;
    rule.cpu = limit->first;
    rule.seconds = limit->second;
    rule.action = chosen;
    g.rules.push_back(std::move(rule));
    rules_changed();
}

/// A rule that keeps the selected program at the priority it has now.
void keep_rule() {
    const tmg::Row* row = current();
    if (row == nullptr || row->pids.empty()) {
        return;
    }
    const tmg::Proc* p = proc_of(row->pids[0]);
    const auto priority = p != nullptr ? tmg::priority_of(p->pid) : std::nullopt;
    if (p == nullptr || !priority || !tmg::keep_priority(g.rules, p->name, *priority)) {
        info(g.main, t(Text::tm_rule_cannot));
        return;
    }
    const std::wstring name = p->name;
    rules_changed();
    info(g.main, tf<Text::tm_rule_kept>(name));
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
    load_rules();
    g.rule_words = {std::wstring(t(Text::tm_rule_limit)), std::wstring(t(Text::tm_rule_lower)), std::wstring(t(Text::tm_rule_notify)), std::wstring(t(Text::tm_rule_keep)),
        std::wstring(t(Text::tm_rule_every)), std::wstring(t(Text::tm_rule_off)), {}};
    for (std::size_t i = 0; i < std::size(kPriorities); ++i) {
        g.rule_words.priorities[i] = t(kPriorities[i].name); // the same order as tmg::kPriorityClasses
    }
    if (const auto config = load_config(config_path())) {
        if (const auto tray = config.value().get("taskmgr", "tray")) {
            g.to_tray = *tray == "1";
        }
    }
    for (const bool on : {false, true}) {
        const Menu menu[] = {{L"", {{kOpen, std::wstring(t(Text::tm_open))}, {on ? kTrayOff : kTrayOn, std::wstring(t(on ? Text::tm_tray_off : Text::tm_tray_on))}, {0, L""},
            {kQuit, std::wstring(t(Text::tm_quit))}}}};
        g.tray_menus[on ? 1 : 0] = GetSubMenu(make_menu(menu), 0); // the bar around it lives as long as the program
    }
    g.show_message = RegisterWindowMessageW(L"WinCppTaskManagerShow");
    g.taskbar_message = RegisterWindowMessageW(L"TaskbarCreated");
    ChangeWindowMessageFilterEx(h, g.show_message, MSGFLT_ALLOW, nullptr); // a second start without rights may wake an elevated window
    add_tray_icon();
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
    case kKeep:
        if (process_page()) {
            keep_rule();
        }
        break;
    case kRuleLower:
    case kRuleNotify:
        if (g.page == tmg::Page::rules) {
            new_rule(tmg::RuleAction::lower);
        }
        break;
    case kRuleToggle:
    case kRuleRemove:
        if (g.page == tmg::Page::rules) {
            if (const auto index = current_rule()) {
                if (id == kRuleToggle) {
                    g.rules[*index].enabled = !g.rules[*index].enabled;
                } else {
                    g.rules.erase(g.rules.begin() + static_cast<std::ptrdiff_t>(*index));
                }
                rules_changed();
            }
        }
        break;
    case kOpen: open_window(); break;
    case kQuit: DestroyWindow(h); break;
    case kTrayOn:
    case kTrayOff: set_to_tray(id == kTrayOn); break;
    case kRefresh: refresh(true); break;
    case kElevate:
        if (relaunch_elevated(L"--replace")) { // the new one must not find this window and leave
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
    if (msg == g.show_message && msg != 0) { // the program was started again
        open_window();
        return 0;
    }
    if (msg == g.taskbar_message && msg != 0) { // the shell restarted and lost the icons
        add_tray_icon();
        return 0;
    }
    switch (msg) {
    case WM_CLOSE:
        close_window(h);
        return 0;
    case kTrayMessage:
        if (LOWORD(lp) == WM_LBUTTONUP || LOWORD(lp) == WM_LBUTTONDBLCLK) {
            open_window();
        } else if (LOWORD(lp) == WM_RBUTTONUP) {
            POINT at = {};
            GetCursorPos(&at);
            SetForegroundWindow(h); // or the menu would not close on a click elsewhere
            popup(g.tray_menus[g.to_tray.value_or(false) ? 1 : 0], h, at.x, at.y);
        }
        return 0;
    case WM_CREATE:
        create(h);
        return 0;
    case WM_SIZE: {
        const SIZE c = client(h);
        const int width = static_cast<int>(c.cx), height = static_cast<int>(c.cy);
        const int top = px(36), bottom = px(26), tab = px(108);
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
        if (g.tray_icon) {
            NOTIFYICONDATAW data = tray_data();
            Shell_NotifyIconW(NIM_DELETE, &data);
        }
        if (g.rules_dirty) {
            save_rules();
        }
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
    // one task manager: a second start shows the window of the first, which may be hidden in the tray
    if (std::wstring_view(GetCommandLineW()).find(L"--replace") == std::wstring_view::npos) {
        if (const HWND other = FindWindowW(kClass, nullptr)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(other, &pid);
            AllowSetForegroundWindow(pid);
            PostMessageW(other, RegisterWindowMessageW(L"WinCppTaskManagerShow"), 0, 0);
            return 0;
        }
    }
    const HWND main = window(kClass, t(Text::tm_title), 1160, 640, window_proc);
    const Key keys[] = {{false, VK_F5, kRefresh}};
    return run(main, keys);
}
