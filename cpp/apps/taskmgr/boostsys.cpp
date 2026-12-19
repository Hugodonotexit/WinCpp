#include "boostsys.h"

#include <algorithm>
#include <filesystem>
#include <mutex>
#include <thread>
#include <vector>

#include <windows.h>
#include <winternl.h>

#include <wil/resource.h>

#include <wincpp/files.h>
#include <wincpp/journal.h>
#include <wincpp/processes.h>
#include <wincpp/registry.h>
#include <wincpp/tasks.h>
#include <wincpp/utf16.h>

#include "autostart.h"
#include "system.h"

extern "C" NTSYSAPI NTSTATUS NTAPI NtSetSystemInformation(int information_class, void* information, ULONG length);

namespace wincpp::taskmgr::boost {

namespace {

constexpr int kMemoryListInformation = 80; // SystemMemoryListInformation
constexpr int kPurgeStandbyList = 4;       // MemoryPurgeStandbyList
constexpr wchar_t kIfeo[] = LR"(HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Image File Execution Options\)";

/// SYSTEM_MEMORY_LIST_INFORMATION, in pages.
struct MemoryLists {
    SIZE_T zero, free, modified, modified_no_write, bad;
    SIZE_T by_priority[8]; // the standby list
    SIZE_T repurposed[8];
    SIZE_T modified_page_file;
};

std::mutex g_lock;
std::vector<Id> g_busy;

std::filesystem::path journal_folder() {
    return install_root() / L"journal";
}

std::filesystem::path journal_file(std::wstring_view name) {
    return journal_folder() / (std::wstring(kJournalPrefix) + std::wstring(name) + L".journal");
}

bool present(const std::filesystem::path& file) {
    std::error_code ec;
    return std::filesystem::exists(file, ec);
}

/// A task that runs as SYSTEM must not point at a file a plain user can replace: only the installed copy will do.
bool installed_copy() {
    std::error_code ec;
    return std::filesystem::equivalent(wincpp::exe_path().parent_path(), install_root(), ec);
}

std::optional<std::filesystem::path> debloat_exe() {
    for (const std::filesystem::path& folder : {wincpp::exe_path().parent_path(), install_root()}) {
        if (present(folder / L"wincpp-debloat.exe")) {
            return folder / L"wincpp-debloat.exe";
        }
    }
    return std::nullopt;
}

void allow_memory_lists() {
    wil::unique_handle token;
    TOKEN_PRIVILEGES wanted = {};
    wanted.PrivilegeCount = 1;
    wanted.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token) && LookupPrivilegeValueW(nullptr, SE_PROF_SINGLE_PROCESS_NAME, &wanted.Privileges[0].Luid)) {
        AdjustTokenPrivileges(token.get(), FALSE, &wanted, 0, nullptr, nullptr);
    }
}

std::optional<Memory> memory() {
    static std::once_flag once;
    std::call_once(once, allow_memory_lists);
    MemoryLists lists = {};
    if (NtQuerySystemInformation(static_cast<SYSTEM_INFORMATION_CLASS>(kMemoryListInformation), &lists, sizeof(lists), nullptr) < 0) {
        return std::nullopt;
    }
    SYSTEM_INFO system = {};
    GetSystemInfo(&system);
    MEMORYSTATUSEX status = {sizeof(status)};
    GlobalMemoryStatusEx(&status);
    std::uint64_t standby = 0;
    for (const SIZE_T pages : lists.by_priority) {
        standby += pages;
    }
    return Memory{status.ullTotalPhys, (static_cast<std::uint64_t>(lists.zero) + lists.free) * system.dwPageSize, standby * system.dwPageSize};
}

Result<void> purge() {
    int command = kPurgeStandbyList;
    const NTSTATUS status = NtSetSystemInformation(kMemoryListInformation, &command, sizeof(command));
    if (status < 0) {
        wchar_t code[16] = {};
        swprintf_s(code, L"0x%08lX", static_cast<unsigned long>(status));
        return Error{std::wstring(L"NTSTATUS ") + code};
    }
    return {};
}

// ---- profiles ----

std::filesystem::path profile_file() {
    return journal_folder() / kProfileFile;
}

std::optional<Profile> active_profile() {
    const auto text = read_file(profile_file());
    return text && text.value() ? parse_profile(*text.value()) : std::nullopt;
}

/// A process of the signed-in user that has no administrator rights to hand on: the shell, or one of ours that
/// stands in for it.
wil::unique_handle plain_parent() {
    DWORD session = 0, pid = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    if (const HWND shell = GetShellWindow(); shell != nullptr) {
        GetWindowThreadProcessId(shell, &pid);
    }
    if (pid == 0) {
        for (const ProcessInfo& process : list_processes()) {
            DWORD its = 0;
            const bool stands_in = iequals(process.exe, L"explorer.exe") || iequals(process.exe, L"wincpp-taskbar.exe") || iequals(process.exe, L"wincpp-desktop.exe");
            if (stands_in && ProcessIdToSessionId(process.pid, &its) && its == session) {
                pid = process.pid;
                break;
            }
        }
    }
    return wil::unique_handle(pid != 0 ? OpenProcess(PROCESS_CREATE_PROCESS, FALSE, pid) : nullptr);
}

/// Starts a command with the rights of `parent`, not with ours.
bool run_plain(HANDLE parent, const std::wstring& command) {
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    if (size == 0) {
        return false;
    }
    std::vector<std::byte> buffer(size);
    const auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
    if (list == nullptr || !InitializeProcThreadAttributeList(list, 1, 0, &size)) {
        return false;
    }
    const auto free_list = wil::scope_exit([&] { DeleteProcThreadAttributeList(list); });
    HANDLE handle = parent;
    if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_PARENT_PROCESS, &handle, sizeof(handle), nullptr, nullptr)) {
        return false;
    }
    STARTUPINFOEXW start = {};
    start.StartupInfo.cb = sizeof(start);
    start.lpAttributeList = list;
    std::wstring line = command; // CreateProcess may write into it
    wil::unique_process_information made;
    const std::filesystem::path folder = std::filesystem::path(command_exe(command)).parent_path();
    return CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT, nullptr,
               folder.empty() ? nullptr : folder.c_str(), &start.StartupInfo, &made) != FALSE;
}

Result<std::wstring> profile_off() {
    const auto profile = active_profile();
    if (!profile) {
        return std::wstring(t(Text::tm_boost_no_profile));
    }
    std::size_t started = 0, launched = 0;
    for (const std::wstring& service : profile->services) {
        const unsigned long code = control_service(service, true);
        started += code == ERROR_SUCCESS || code == ERROR_SERVICE_ALREADY_RUNNING ? 1 : 0;
    }
    // without such a process the programs stay closed: started from here they would run as administrator
    if (const wil::unique_handle parent = plain_parent()) {
        for (const std::wstring& command : profile->commands) {
            launched += !command_exe(command).empty() && run_plain(parent.get(), command) ? 1 : 0;
        }
    }
    std::error_code ec;
    if (!std::filesystem::remove(profile_file(), ec) && ec) {
        return Error{to_wide(ec.message())};
    }
    return tf<Text::tm_boost_profile_off>(std::to_wstring(started), std::to_wstring(launched));
}

Result<std::wstring> profile_on(Id id) {
    if (active_profile()) {
        if (const auto off = profile_off(); !off) {
            return off;
        }
    }
    // first what will be stopped goes into the file, then it is stopped: a crash in between leaves a file that
    // starts a little too much again, never one that forgets something
    Profile profile{id, {}, {}};
    const std::vector<Service> all = services();
    for (const std::wstring_view wanted : profile_services(id)) {
        const auto found = std::find_if(all.begin(), all.end(), [&](const Service& s) { return s.running && iequals(s.name, wanted); });
        if (found != all.end()) {
            profile.services.push_back(found->name);
        }
    }
    std::vector<std::uint32_t> to_close;
    for (const Sample& process : snapshot()) {
        const Program* program = profile_program(id, process.name);
        if (program == nullptr) {
            continue;
        }
        to_close.push_back(process.pid);
        const wchar_t* again = program->again;
        const auto path = again != nullptr ? exe_path(process.pid) : std::nullopt;
        if (path && again != nullptr) {
            std::wstring command = restart_command(*path, again);
            if (std::find(profile.commands.begin(), profile.commands.end(), command) == profile.commands.end()) {
                profile.commands.push_back(std::move(command));
            }
        }
    }
    std::error_code ec;
    std::filesystem::create_directories(journal_folder(), ec);
    if (const auto written = write_file_atomic(profile_file(), format_profile(profile)); !written) {
        return written.error();
    }
    std::size_t stopped = 0, closed = 0;
    for (const std::wstring& service : profile.services) {
        stopped += control_service(service, false) == ERROR_SUCCESS ? 1 : 0;
    }
    for (const std::uint32_t pid : to_close) {
        closed += end_process(pid) == ERROR_SUCCESS ? 1 : 0;
    }
    return tf<Text::tm_boost_profile_on>(std::to_wstring(stopped), std::to_wstring(closed));
}

// ---- journal switches ----

Result<std::wstring> undo_journal(std::wstring_view name) {
    if (!present(journal_file(name))) {
        return std::wstring(t(Text::tm_boost_restored));
    }
    auto journal = journal::Journal::open(journal_file(name));
    if (!journal) {
        return journal.error();
    }
    if (const auto undone = journal.value().undo(); !undone) {
        return undone.error();
    }
    return std::wstring(t(Text::tm_boost_restored));
}

Result<std::wstring> shell_on() {
    wchar_t system[MAX_PATH] = {};
    GetSystemDirectoryW(system, MAX_PATH);
    const RegValue blocker = reg_sz(std::wstring(system) + LR"(\systray.exe)");
    auto journal = journal::Journal::open(journal_file(L"shell"));
    if (!journal) {
        return journal.error();
    }
    std::size_t blocked = 0;
    for (const std::wstring_view exe : kShellExes) {
        const std::wstring key = kIfeo + std::wstring(exe);
        const auto now = reg_read(key, L"Debugger");
        const auto text = now && now.value() ? reg_as_string(*now.value()) : std::nullopt;
        if (now && now.value() && !(text && is_blocker(*text))) {
            continue; // somebody else's debugger: not ours to replace
        }
        if (const auto set = journal.value().set_reg(key, L"Debugger", blocker); !set) {
            journal.value().discard_if_empty();
            return set.error();
        }
        kill_processes(exe);
        ++blocked;
    }
    journal.value().discard_if_empty();
    return tf<Text::tm_boost_blocked>(std::to_wstring(blocked));
}

Result<std::wstring> watch_on() {
    auto journal = journal::Journal::open(journal_file(L"memauto"));
    if (!journal) {
        return journal.error();
    }
    const tasks::AtLogon task{std::wstring(kWatchTask), wincpp::exe_path().native(), L"--memwatch"};
    if (const auto added = journal.value().add_system_task(task); !added) {
        journal.value().discard_if_empty();
        return added.error();
    }
    if (const auto run = tasks::run(kWatchTask); !run) {
        return run.error();
    }
    return std::wstring(t(Text::tm_boost_turned_on));
}

Result<std::wstring> watch_off() {
    (void)tasks::stop(kWatchTask); // the watch also ends by itself once its journal is gone
    return undo_journal(L"memauto");
}

Result<std::wstring> tweak(std::wstring_view group, bool on) {
    const auto exe = debloat_exe();
    if (!exe) {
        return Error{std::wstring(t(Text::tm_boost_no_debloat))};
    }
    const auto ran = run_captured(*exe, std::wstring(on ? L"--apply --" : L"--undo --") + std::wstring(group));
    if (!ran) {
        return ran.error();
    }
    if (ran.value().code != 0) {
        // the program's last line says what went wrong
        std::string_view output = ran.value().output;
        while (!output.empty() && (output.back() == '\n' || output.back() == '\r')) {
            output.remove_suffix(1);
        }
        const auto line = output.rfind('\n');
        return Error{to_wide(line == std::string_view::npos ? output : output.substr(line + 1))};
    }
    return std::wstring(t(on ? Text::tm_boost_turned_on : Text::tm_boost_restored));
}

Result<std::wstring> run(Id id, bool on) {
    switch (id) {
    case Id::game:
    case Id::work: return on ? profile_on(id) : profile_off();
    case Id::mem_now: {
        const auto before = memory();
        if (const auto done = purge(); !done) {
            return done.error();
        }
        const auto after = memory();
        const std::uint64_t freed = before && after && after->free > before->free ? after->free - before->free : 0;
        return tf<Text::tm_boost_freed>(format_memory(freed, decimal_point()));
    }
    case Id::mem_auto: return on ? watch_on() : watch_off();
    case Id::shell: return on ? shell_on() : undo_journal(L"shell");
    default: return tweak(*debloat_group(id), on);
    }
}

bool busy(Id id) {
    const std::lock_guard lock(g_lock);
    return std::find(g_busy.begin(), g_busy.end(), id) != g_busy.end();
}

} // namespace

State state(Id id, bool elevated) {
    if (busy(id)) {
        return {Status::busy, {}};
    }
    if (!elevated) {
        return {Status::unavailable, std::wstring(t(Text::tm_boost_need_admin))};
    }
    const auto on = [](bool yes) { return State{yes ? Status::on : Status::off, {}}; };
    switch (id) {
    case Id::game:
    case Id::work: {
        const auto profile = active_profile();
        return on(profile && profile->id == id);
    }
    case Id::mem_now: {
        const auto lists = memory();
        if (!lists) {
            return {Status::unavailable, std::wstring(t(Text::tm_boost_no_right))};
        }
        const wchar_t point = decimal_point();
        return {Status::info, tf<Text::tm_boost_mem_state>(format_memory(lists->free, point), format_memory(lists->standby, point))};
    }
    case Id::mem_auto:
        if (present(journal_file(L"memauto"))) {
            return on(true); // it can always be turned off
        }
        return installed_copy() ? on(false) : State{Status::unavailable, std::wstring(t(Text::tm_boost_need_installed))};
    case Id::shell:
        if (present(journal_file(L"shell"))) {
            return on(true);
        }
        return present(install_root() / L"wincpp-taskbar.exe") ? on(false) : State{Status::unavailable, std::wstring(t(Text::tm_boost_need_taskbar))};
    default:
        if (present(journal_folder() / (L"tweaks-" + std::wstring(*debloat_group(id)) + L".journal"))) {
            return on(true);
        }
        return debloat_exe() ? on(false) : State{Status::unavailable, std::wstring(t(Text::tm_boost_no_debloat))};
    }
}

std::optional<std::wstring> start(Id id, bool on, HWND window, UINT message) {
    const State now = state(id, is_elevated());
    if (now.status == Status::busy) {
        return std::wstring(t(Text::tm_boost_busy));
    }
    if (now.status == Status::unavailable) {
        return now.note;
    }
    if (id == Id::mem_now && !on) {
        return std::wstring(t(Text::tm_boost_once));
    }
    {
        const std::lock_guard lock(g_lock);
        g_busy.push_back(id);
    }
    std::thread([id, on, window, message] {
        const Result<std::wstring> result = run(id, on);
        {
            const std::lock_guard lock(g_lock);
            std::erase(g_busy, id);
        }
        const std::wstring name(t(title(id)));
        auto text = std::make_unique<std::wstring>(result ? tf<Text::tm_boost_done>(name, result.value()) : tf<Text::tm_boost_failed>(name, result.error().message));
        if (PostMessageW(window, message, 0, reinterpret_cast<LPARAM>(text.get()))) {
            (void)text.release(); // the window deletes it
        }
    }).detach();
    return std::nullopt;
}

int memory_watch() {
    if (!is_elevated()) {
        return 1;
    }
    ULONGLONG last = 0;
    while (present(journal_file(L"memauto"))) {
        const ULONGLONG now = GetTickCount64();
        const std::int64_t since = last == 0 ? kPurgeGapSeconds : static_cast<std::int64_t>((now - last) / 1000);
        if (const auto lists = memory(); lists && should_purge(*lists, since) && purge()) {
            last = now;
        }
        Sleep(kWatchSeconds * 1000);
    }
    return 0;
}

} // namespace wincpp::taskmgr::boost
