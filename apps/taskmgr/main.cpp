// wincpp-taskmgr: what runs and what it costs. Processes (one line per program), Details (one per process),
// Performance (a minute of graphs), App history (a line a minute), Startup, Users, Services, Rules, and "What is slow" in plain words. It sits in the
// tray, where it goes on recording the history and applying the rules when its window is closed. The process pages refresh every second; search and sorting work on every page.
#include <algorithm>
#include <filesystem>
#include <memory>
#include <limits>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/processes.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>
#include <wincpp/ui/place.h>
#include <wincpp/ui/ui.h>

#include <shellapi.h>
#include <shlobj.h>

#include "appinfo.h"
#include "autostart.h"
#include "boostsys.h"
#include "hints.h"
#include "netuse.h"
#include "perfview.h"
#include "procs.h"
#include "procrules.h"
#include "sampler.h"
#include "sigcheck.h"
#include "suspect.h"
#include "system.h"
#include "tables.h"
#include "usage.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace tmg = wincpp::taskmgr;

namespace {

constexpr UINT kListId = 1, kSearchId = 2, kStatusId = 3, kTitleId = 4, kMoreId = 5, kTabFirst = 10;
enum Command : UINT {
    kEnd = 1001, kLocation, kElevate, kRefresh, kStart, kStop, kEnable, kDisable, kKeep, kRuleLower, kRuleNotify, kRuleToggle, kRuleRemove,
    kOpen, kQuit, kTrayOn, kTrayOff, kBoostOn, kBoostOff, kProperties, kPriorityFirst = 1100
};
constexpr UINT_PTR kTimer = 1;
constexpr UINT kTrayMessage = WM_APP + 2; // the mouse on the tray icon
constexpr wchar_t kClass[] = L"WinCppTaskManager";
constexpr UINT kInfoMessage = WM_APP + 1; // the worker has read descriptions and icons
constexpr UINT kBoostMessage = WM_APP + 3; // a Boost switch has finished: the LPARAM is a std::wstring* to delete
constexpr UINT kSamplerMessage = WM_APP + 4; // the performance counters are open: the LPARAM is a tmg::Sampler* to own

struct Priority {
    Text name;
    DWORD value;
};
constexpr Priority kPriorities[] = {{Text::tm_low, IDLE_PRIORITY_CLASS}, {Text::tm_below, BELOW_NORMAL_PRIORITY_CLASS}, {Text::tm_normal, NORMAL_PRIORITY_CLASS},
    {Text::tm_above, ABOVE_NORMAL_PRIORITY_CLASS}, {Text::tm_high, HIGH_PRIORITY_CLASS}};
struct PageTab {
    tmg::Page page;
    Text name;
    wchar_t glyph; // its picture in the list of pages of the Windows 11 look
};
constexpr PageTab kPages[] = {{tmg::Page::processes, Text::tm_processes, L'\xE74C'}, {tmg::Page::performance, Text::tm_performance, L'\xE9D9'},
    {tmg::Page::history, Text::tm_history, L'\xE81C'}, {tmg::Page::startup, Text::tm_startup, L'\xE7E8'}, {tmg::Page::users, Text::tm_users, L'\xE716'},
    {tmg::Page::details, Text::tm_details, L'\xE8FD'}, {tmg::Page::services, Text::tm_services, L'\xE90F'}, {tmg::Page::rules, Text::tm_rules, L'\xE762'},
    {tmg::Page::slow, Text::tm_slow, L'\xE916'}, {tmg::Page::suspect, Text::tm_suspect, L'\xE7BA'}, {tmg::Page::boost, Text::tm_boost, L'\xE945'}};

/// A command with a button of its own in the Windows 11 look; the rest of a page's menu opens from "More".
struct Tool {
    UINT id;
    wchar_t glyph;
    Text name;
};
constexpr std::size_t kMostTools = 3;

struct State {
    HWND main = nullptr, list = nullptr, search = nullptr, status = nullptr, perf = nullptr;
    std::unique_ptr<tmg::Sampler> sampler;
    std::unique_ptr<tmg::AppInfos> infos;
    std::unique_ptr<tmg::NetUse> net;                  // nothing without administrator rights: the Network column stays empty
    std::unique_ptr<tmg::SignatureCache> signatures;   // made when "Worth a look" is first opened
    std::vector<std::wstring> open_users;              // the keys of the Users rows that show their processes
    bool elevated = false;
    std::wstring boost_said;                           // what the last Boost switch reported; the status line shows it there
    HWND tabs[std::size(kPages)] = {};
    HWND title = nullptr, more = nullptr, tools[kMostTools] = {};
    std::size_t tool_count = 0;
    wil::unique_hfont title_font;
    bool bar = false; // the Windows 11 look: pages down the left side and a bar of commands, no menu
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
        {L"Finding", Text::tm_col_finding}, {L"Network", Text::tm_col_network}, {L"Level", Text::tm_col_level}, {L"Why", Text::tm_col_why},
        {L"Switch", Text::tm_col_switch}, {L"State", Text::tm_col_state}, {L"What it does", Text::tm_col_does}};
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

std::wstring reason_text(const tmg::Reason& reason) {
    const auto arg = [&](std::size_t i) { return i < reason.args.size() ? reason.args[i] : std::wstring(); };
    switch (reason.kind) {
    case tmg::Reason::Kind::fake_system: return tf<Text::tm_sus_fake_system>(arg(0), arg(1));
    case tmg::Reason::Kind::file_gone: return std::wstring(t(Text::tm_sus_gone));
    case tmg::Reason::Kind::risky_folder: {
        const Text folder = reason.folder == tmg::Reason::Folder::temp ? Text::tm_sus_dir_temp
            : reason.folder == tmg::Reason::Folder::downloads ? Text::tm_sus_dir_downloads
            : reason.folder == tmg::Reason::Folder::recycle_bin ? Text::tm_sus_dir_bin : Text::tm_sus_dir_public;
        return tf<Text::tm_sus_from>(std::wstring(t(folder)), arg(0));
    }
    case tmg::Reason::Kind::signature_bad: return std::wstring(t(Text::tm_sus_sig_bad));
    case tmg::Reason::Kind::unsigned_risky: return std::wstring(t(Text::tm_sus_unsigned_risky));
    case tmg::Reason::Kind::unsigned_file: return std::wstring(t(Text::tm_sus_unsigned));
    case tmg::Reason::Kind::wrong_parent: return tf<Text::tm_sus_parent>(arg(0), arg(1), arg(2));
    }
    return {};
}

/// "Worth a look": one row for each program file that something stands out about.
std::vector<tmg::Row> suspect_rows() {
    if (!g.signatures) {
        g.signatures = std::make_unique<tmg::SignatureCache>();
    }
    static const std::wstring windows = [] {
        wchar_t folder[MAX_PATH] = {};
        const UINT n = GetWindowsDirectoryW(folder, MAX_PATH);
        return n > 0 && n < MAX_PATH ? std::wstring(folder) : std::wstring();
    }();
    std::unordered_map<std::uint32_t, const tmg::Proc*> by_pid;
    for (const tmg::Proc& p : g.procs) {
        by_pid[p.pid] = &p;
    }
    std::vector<tmg::Row> rows;
    std::vector<std::wstring> seen;
    for (const tmg::Proc& p : g.procs) {
        std::wstring key = tmg::lower(p.path.empty() ? p.name : p.path);
        if (p.pid == 0 || std::find(seen.begin(), seen.end(), key) != seen.end()) {
            continue; // a program that runs many times is told once
        }
        const auto parent = by_pid.find(p.parent);
        tmg::Facts facts;
        facts.name = p.name;
        facts.path = p.path;
        if (parent != by_pid.end() && p.parent != 0) {
            facts.parent = parent->second->name;
        }
        facts.exists = !tmg::file_missing(p.path);
        facts.signature = p.path.empty() ? tmg::Signature::unknown : g.signatures->get(p.path);
        facts.windows = windows;
        const std::vector<tmg::Reason> reasons = tmg::assess(facts);
        if (reasons.empty()) {
            continue;
        }
        std::wstring why;
        for (const tmg::Reason& reason : reasons) {
            why += (why.empty() ? L"" : L"  \xB7  ") + reason_text(reason);
        }
        const int level = reasons.front().level;
        tmg::Row row;
        row.key = key;
        row.cells = {p.description.empty() ? std::wstring(tmg::without_exe(p.name)) : p.description, std::to_wstring(p.pid),
            std::wstring(t(level >= 3 ? Text::tm_sus_high : level == 2 ? Text::tm_sus_medium : Text::tm_sus_low)), std::move(why)};
        row.sort = {std::numeric_limits<double>::quiet_NaN(), static_cast<double>(p.pid), static_cast<double>(level), std::numeric_limits<double>::quiet_NaN()};
        row.pids = {p.pid};
        row.icon = p.path;
        rows.push_back(std::move(row));
        seen.push_back(std::move(key));
    }
    if (rows.empty()) {
        tmg::Row row;
        row.key = L"none";
        row.cells = {std::wstring(), std::wstring(), std::wstring(), std::wstring(t(Text::tm_sus_none))};
        row.sort = {0, 0, 0, 0};
        rows.push_back(std::move(row));
    }
    return rows;
}

std::vector<tmg::Row> boost_rows() {
    std::vector<tmg::boost::State> states;
    for (const tmg::boost::Id id : tmg::boost::kAll) {
        states.push_back(tmg::boost::state(id, g.elevated));
    }
    return tmg::boost::rows(states, {std::wstring(t(Text::tm_boost_on)), std::wstring(t(Text::tm_boost_off)), std::wstring(t(Text::tm_boost_busy))});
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
    case tmg::Page::suspect: return suspect_rows();
    case tmg::Page::boost: return boost_rows();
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
    data.hIcon = wincpp::ui::app_icon();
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
    if (g.page == tmg::Page::users) {
        // a mark says that a row opens; an open one has its processes under it, in the table's order
        for (tmg::Row& row : rows) {
            const bool open = std::find(g.open_users.begin(), g.open_users.end(), row.key) != g.open_users.end();
            row.cells[0] = (open ? L"\x25BE " : L"\x25B8 ") + row.cells[0];
        }
        tmg::open_rows(rows, g.open_users, [](const tmg::Row& user) {
            std::vector<tmg::Row> under = tmg::user_process_rows(g.procs, user.key, t(Text::tm_system_user), g.point);
            tmg::sort_rows(under, static_cast<std::size_t>(g.sort_column), g.descending);
            return under;
        });
    }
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
        const double seconds = g.last_ticks == 0 ? 0 : static_cast<double>(now - g.last_ticks) / 10'000'000.0;
        g.procs = g.tracker.update(samples, g.last_ticks == 0 ? 0 : now - g.last_ticks, tmg::core_count());
        if (g.infos) {
            g.infos->fill(g.procs);
        }
        if (g.net) {
            const auto bytes = g.net->take();
            for (tmg::Proc& p : g.procs) {
                const auto used = bytes.find(p.pid);
                p.net = used != bytes.end() && seconds > 0 ? static_cast<double>(used->second) / seconds : 0;
            }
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
    if (g.sampler) { // not in the first moment, while the counters are being opened: that would draw a second of nothing
        tmg::perf_view_add(g.perf, sample); // every second on every page: the graphs open with a full minute
    }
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
    const std::wstring& line = g.page == tmg::Page::boost && !g.boost_said.empty() ? g.boost_said : status;
    if (!notice && text(g.status) != line) {
        set_text(g.status, line);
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
    if (process_page() || g.page == tmg::Page::services || g.page == tmg::Page::users || g.page == tmg::Page::slow || g.page == tmg::Page::suspect || g.page == tmg::Page::boost || all) {
        show();
    }
}

/// The Windows 11 look: the first column takes the room the others leave, so the table fills the window.
void stretch_first() {
    const auto info = tmg::columns(g.page);
    if (!g.bar || info.empty()) {
        return;
    }
    RECT r = {};
    GetClientRect(g.list, &r);
    int others = 0;
    for (std::size_t i = 1; i < info.size(); ++i) {
        others += static_cast<int>(SendMessageW(g.list, LVM_GETCOLUMNWIDTH, i, 0));
    }
    const int wanted = std::max(px(info[0].width), static_cast<int>(r.right) - others - px(8));
    if (wanted != static_cast<int>(SendMessageW(g.list, LVM_GETCOLUMNWIDTH, 0, 0))) {
        SendMessageW(g.list, LVM_SETCOLUMNWIDTH, 0, wanted);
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
        add(kProperties, Text::fm_m_properties);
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
    } else if (page == tmg::Page::boost) {
        add(kBoostOn, Text::tm_boost_turn_on);
        add(kBoostOff, Text::tm_boost_turn_off);
    }
    if (!items.empty()) {
        items.push_back({0, L""});
    }
    add(kRefresh, Text::tm_refresh, L"\tF5");
    add(kElevate, Text::tm_elevate);
    const Menu menus[] = {{std::wstring(t(Text::tm_action)), std::move(items)}};
    return make_menu(menus);
}

std::span<const Tool> tools_of(tmg::Page page) {
    static constexpr Tool processes[] = {{kEnd, L'\xE711', Text::tm_end}, {kLocation, L'\xE8DA', Text::tm_location}};
    static constexpr Tool services[] = {{kStart, L'\xE768', Text::tm_start}, {kStop, L'\xE71A', Text::tm_stop}};
    static constexpr Tool rules[] = {{kRuleLower, L'\xE710', Text::tm_rule_new}, {kRuleToggle, L'\xE7E8', Text::tm_rule_toggle}, {kRuleRemove, L'\xE74D', Text::tm_rule_remove}};
    static constexpr Tool startup[] = {{kEnable, L'\xE73E', Text::tm_enable}, {kDisable, L'\xE711', Text::tm_disable}};
    static constexpr Tool boost[] = {{kBoostOn, L'\xE945', Text::tm_boost_turn_on}, {kBoostOff, L'\xE711', Text::tm_boost_turn_off}};
    switch (page) {
    case tmg::Page::processes:
    case tmg::Page::details: return processes;
    case tmg::Page::services: return services;
    case tmg::Page::rules: return rules;
    case tmg::Page::startup: return startup;
    case tmg::Page::boost: return boost;
    default: return {};
    }
}

/// What stands around the list for the page and the look: the menu bar, or the page's name and its commands.
void show_chrome() {
    g.bar = is_fluent(current_style());
    std::size_t index = 0;
    for (std::size_t i = 0; i < std::size(kPages); ++i) {
        set_kind(g.tabs[i], g.bar ? Kind::nav : Kind::page);
        if (kPages[i].page == g.page) {
            index = i;
        }
    }
    const auto tools = tools_of(g.page);
    g.tool_count = g.bar ? std::min(tools.size(), kMostTools) : 0;
    for (std::size_t i = 0; i < kMostTools; ++i) {
        if (i < g.tool_count) {
            SetWindowLongPtrW(g.tools[i], GWLP_ID, static_cast<LONG_PTR>(tools[i].id));
            set_text(g.tools[i], t(tools[i].name));
            set_glyph(g.tools[i], tools[i].glyph);
        }
        ShowWindow(g.tools[i], i < g.tool_count ? SW_SHOW : SW_HIDE);
    }
    set_text(g.title, t(kPages[index].name));
    ShowWindow(g.title, g.bar ? SW_SHOW : SW_HIDE);
    ShowWindow(g.more, g.bar ? SW_SHOW : SW_HIDE);
    if (g.bar) {
        if (GetMenu(g.main) != nullptr) {
            SetMenu(g.main, nullptr);
        }
    } else {
        show_menu(g.main, g.menus[index]);
    }
    SendMessageW(g.main, WM_SIZE, 0, 0);
    RedrawWindow(g.main, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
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
    show_chrome();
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

/// A change that Windows refused: without administrator rights that is the likely reason, and a restart with them is offered.
void failed(std::wstring_view what, unsigned long code) {
    if (code == ERROR_ACCESS_DENIED && !is_elevated()) {
        if (confirm(g.main, t(Text::tm_need_admin))) {
            PostMessageW(g.main, WM_COMMAND, kElevate, 0); // posted: the caller is not through with its row yet
        }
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
    // our file manager when it is installed (Windows finds it by its name): it opens the folder with the file selected
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(g.main, L"open", L"wincpp-files.exe", (L"\"" + *path + L"\"").c_str(), nullptr, SW_SHOW)) <= 32) {
        ShellExecuteW(g.main, L"open", L"explorer.exe", (L"/select,\"" + *path + L"\"").c_str(), nullptr, SW_SHOW);
    }
}

/// Windows' own box about the program's file.
void show_properties() {
    const tmg::Row* row = current();
    const auto path = row != nullptr && !row->pids.empty() ? tmg::exe_path(row->pids[0]) : std::nullopt;
    if (!path) {
        info(g.main, t(Text::tm_no_path));
        return;
    }
    SHObjectProperties(g.main, SHOP_FILEPATH, path->c_str(), nullptr);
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

/// Turns the selected Boost switch on or off; no value: the other way round from what it is now.
void boost_switch(std::optional<bool> wanted) {
    const tmg::Row* chosen = current();
    const auto id = chosen != nullptr && chosen->key.starts_with(L"boost:") ? tmg::boost::from_key(std::wstring_view(chosen->key).substr(6)) : std::nullopt;
    if (!id) {
        return;
    }
    const bool on = wanted.value_or(tmg::boost::state(*id, g.elevated).status != tmg::boost::Status::on);
    if (on && tmg::boost::asks_first(*id) && g.elevated
        && !confirm(g.main, tf<Text::tm_boost_ask>(std::wstring(t(tmg::boost::title(*id))), std::wstring(t(tmg::boost::what(*id)))))) {
        return;
    }
    if (const auto refused = tmg::boost::start(*id, on, g.main, kBoostMessage)) {
        g.boost_said = tf<Text::tm_boost_done>(std::wstring(t(tmg::boost::title(*id))), *refused);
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
        set_glyph(g.tabs[i], kPages[i].glyph);
        g.menus[i] = page_menu(kPages[i].page);
    }
    g.search = ctl(h, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, kSearchId);
    SendMessageW(g.search, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(std::wstring(t(Text::tm_search)).c_str()));
    g.list = virtual_list(h, kListId, {});
    g.status = ctl(h, L"STATIC", L"", SS_NOPREFIX | SS_CENTERIMAGE, 0, kStatusId);
    g.title = ctl(h, L"STATIC", L"", SS_NOPREFIX | SS_CENTERIMAGE, 0, kTitleId);
    g.title_font = make_font(font_face(current_style()), 14, FW_SEMIBOLD);
    SendMessageW(g.title, WM_SETFONT, reinterpret_cast<WPARAM>(g.title_font.get()), FALSE);
    for (HWND& tool : g.tools) {
        tool = ctl(h, L"BUTTON", L"", WS_TABSTOP, 0, 0);
        set_kind(tool, Kind::command);
    }
    g.more = ctl(h, L"BUTTON", L"", WS_TABSTOP, 0, kMoreId);
    set_kind(g.more, Kind::command);
    set_glyph(g.more, L'\xE712');
    set_tip(g.more, t(Text::ui_more));
    g.perf = tmg::create_perf_view(h, g.point);
    // opening Windows' counters takes a good part of a second: the window does not wait for them
    std::thread([h] {
        auto made = std::make_unique<tmg::Sampler>();
        if (PostMessageW(h, kSamplerMessage, 0, reinterpret_cast<LPARAM>(made.get()))) {
            (void)made.release(); // the window owns it from here
        }
    }).detach();
    g.infos = std::make_unique<tmg::AppInfos>(h, kInfoMessage);
    g.net = tmg::NetUse::start();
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
            return;
        }
        if (id >= kTabFirst && id < kTabFirst + std::size(kPages) && code == BN_CLICKED) {
            open_page(kPages[id - kTabFirst].page);
            return;
        }
        if (code != BN_CLICKED || id < kMoreId) {
            return;
        }
        SetFocus(g.page == tmg::Page::performance ? g.perf : g.list); // a button of the bar keeps no focus
        if (id == kMoreId) {
            for (std::size_t i = 0; i < std::size(kPages); ++i) {
                if (kPages[i].page == g.page) {
                    RECT at = {};
                    GetWindowRect(g.more, &at);
                    popup(GetSubMenu(g.menus[i], 0), h, at.left, at.bottom + px(2));
                }
            }
            return;
        }
    }
    if (id >= kPriorityFirst && id < kPriorityFirst + std::size(kPriorities)) {
        if (process_page()) {
            set_priority(kPriorities[id - kPriorityFirst].value);
        }
        return;
    }
    // a command comes from the menu of its own page, but a late message must not act on another page
    switch (id) {
    case kProperties:
        if (process_page()) {
            show_properties();
        }
        break;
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
    case kBoostOn:
    case kBoostOff:
        if (g.page == tmg::Page::boost) {
            boost_switch(id == kBoostOn);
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
    } else if (n->code == NM_RCLICK) {
        // the page's commands at the row: the list has selected it by now
        for (std::size_t i = 0; i < std::size(kPages); ++i) {
            if (kPages[i].page == g.page) {
                POINT at = {};
                GetCursorPos(&at);
                popup(GetSubMenu(g.menus[i], 0), g.main, at.x, at.y);
            }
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
    } else if (n->code == LVN_KEYDOWN && GetKeyState(VK_CONTROL) >= 0 && GetKeyState(VK_MENU) >= 0) {
        // letters typed on the list go to the search box, as in Windows' Task Manager
        if (const auto ch = tmg::key_char(reinterpret_cast<const NMLVKEYDOWN*>(lp)->wVKey, GetKeyState(VK_SHIFT) < 0)) {
            if (const auto now = tmg::typed(text(g.search), *ch)) {
                set_text(g.search, *now); // the box tells the window, which filters
                return 1;
            }
        }
    } else if (n->code == LVN_ITEMACTIVATE && g.page == tmg::Page::boost) {
        boost_switch(std::nullopt);
    } else if (n->code == LVN_ITEMACTIVATE && g.page == tmg::Page::users) {
        // Enter or a double click on a user: its processes open under it, or close
        const std::wstring key = selected_key();
        if (key.starts_with(L"user:")) {
            if (const auto open = std::find(g.open_users.begin(), g.open_users.end(), key); open != g.open_users.end()) {
                g.open_users.erase(open);
            } else {
                g.open_users.push_back(key);
            }
            show();
        }
    }
    return 0;
}

/// The Windows 11 look: the pages down the left side; over the list the page's name, its commands and the search box.
void lay_out_fluent(int width, int height) {
    const int side = std::min(px(210), width / 3), head = px(56), bottom = px(28);
    for (std::size_t i = 0; i < std::size(kPages); ++i) {
        place(g.tabs[i], px(6), px(8) + static_cast<int>(i) * px(40), side - px(12), px(36));
    }
    const bool table = g.page != tmg::Page::performance;
    const int search = table ? std::min(px(260), std::max((width - side) / 4, px(60))) : 0;
    place(g.search, width - search - px(12), px(15), search, px(26));
    // right to left: the search box, "More", then the page's commands
    int x = width - px(12) - (table ? search + px(12) : 0) - command_width(g.more);
    place(g.more, x, px(11), command_width(g.more), px(34));
    for (std::size_t i = g.tool_count; i-- > 0;) {
        const int wide = command_width(g.tools[i]);
        x -= wide + px(2);
        place(g.tools[i], x, px(11), wide, px(34));
    }
    place(g.title, side + px(20), px(8), std::max(x - side - px(28), 0), px(40));
    place(g.list, side, head, width - side, height - head - bottom);
    stretch_first();
    place(g.perf, side, head, width - side, height - head - bottom);
    place(g.status, side + px(16), height - bottom, std::max(width - side - px(28), 0), bottom);
}

LRESULT CALLBACK window_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == settings_message() && msg != 0) {
        show_chrome(); // the theme has the new colours already; the menu and the bar of commands change places
        return 0;
    }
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
        if (g.bar) {
            lay_out_fluent(width, height);
            return 0;
        }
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
    case kSamplerMessage:
        g.sampler.reset(reinterpret_cast<tmg::Sampler*>(lp));
        return 0;
    case kBoostMessage:
        if (const std::unique_ptr<std::wstring> said(reinterpret_cast<std::wstring*>(lp)); said) {
            g.boost_said = *said;
        }
        refresh(g.page == tmg::Page::boost);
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
        g.net.reset();   // ends the event session: left behind, it would go on collecting with nobody reading
        g.signatures.reset();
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

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR arguments, _In_ int) {
    if (std::wstring_view(arguments) == L"--memwatch") {
        return tmg::boost::memory_watch(); // the task of the Boost page's memory watch: no window
    }
    apply_configured_language();
    g.elevated = is_elevated();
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
    const HWND main = window(kClass, t(Text::tm_title), 1080, 680, window_proc);
    wchar_t wanted[8] = {}; // WINCPP_TASKMGR_PAGE: the number of the tab to open on, for a look at one page
    if (const DWORD n = GetEnvironmentVariableW(L"WINCPP_TASKMGR_PAGE", wanted, 8); n > 0 && n < 8 && main != nullptr) {
        const int index = _wtoi(wanted);
        if (index >= 0 && static_cast<std::size_t>(index) < std::size(kPages)) {
            open_page(kPages[index].page);
        }
    }
    const Key keys[] = {{false, VK_F5, kRefresh}};
    return run(main, keys);
}
