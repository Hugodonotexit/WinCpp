#include <wincpp/processes.h>

#include <cstddef>
#include <initializer_list>

#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>

#include <wil/resource.h>

#include <wincpp/files.h>
#include <wincpp/utf16.h>

namespace wincpp {

namespace {

/// Windows names a process as it was started: the shell runs by its short path (shell_command in
/// installer/install.cpp), so it is listed as "WINCPP~1.EXE". The file's own name for such a one.
std::wstring long_name(unsigned long pid, std::wstring listed) {
    if (listed.find(L'~') == std::wstring::npos) {
        return listed;
    }
    const wil::unique_process_handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    wchar_t image[MAX_PATH] = {}, whole[MAX_PATH] = {};
    DWORD size = MAX_PATH;
    if (!process || !QueryFullProcessImageNameW(process.get(), 0, image, &size)) {
        return listed;
    }
    const DWORD n = GetLongPathNameW(image, whole, MAX_PATH);
    return n > 0 && n < MAX_PATH ? std::filesystem::path(whole).filename().native() : listed;
}

} // namespace

std::vector<ProcessInfo> list_processes() {
    std::vector<ProcessInfo> out;
    const wil::unique_tool_help_snapshot snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!snapshot) {
        return out;
    }
    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot.get(), &entry); more; more = Process32NextW(snapshot.get(), &entry)) {
        out.push_back(ProcessInfo{entry.th32ProcessID, entry.th32ParentProcessID, long_name(entry.th32ProcessID, entry.szExeFile)});
    }
    return out;
}

bool process_running(std::wstring_view exe_name) {
    for (const ProcessInfo& process : list_processes()) {
        if (iequals(process.exe, exe_name)) {
            return true;
        }
    }
    return false;
}

bool is_elevated() noexcept {
    wil::unique_handle token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    TOKEN_ELEVATION elevation = {};
    DWORD size = 0;
    return GetTokenInformation(token.get(), TokenElevation, &elevation, sizeof(elevation), &size) && elevation.TokenIsElevated != 0;
}

bool relaunch_elevated(std::wstring_view args) {
    const std::wstring exe = exe_path().native();
    const std::wstring args_z(args);
    SHELLEXECUTEINFOW info = {};
    info.cbSize = sizeof(info);
    info.lpVerb = L"runas";
    info.lpFile = exe.c_str();
    info.lpParameters = args_z.c_str();
    info.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&info) != FALSE;
}

Result<unsigned long> run_and_wait(const std::filesystem::path& exe, std::wstring_view args) {
    std::wstring command = L"\"" + exe.native() + L"\" " + std::wstring(args); // CreateProcess may write into it
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    wil::unique_process_information process;
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) {
        return io_error(exe.native(), GetLastError());
    }
    DWORD code = 0;
    if (WaitForSingleObject(process.hProcess, INFINITE) != WAIT_OBJECT_0 || !GetExitCodeProcess(process.hProcess, &code)) {
        return io_error(exe.native(), GetLastError());
    }
    return static_cast<unsigned long>(code);
}

namespace {

/// A process of the signed-in user that has no administrator rights to hand on: the shell, or one that stands in for it.
wil::unique_handle plain_parent() {
    DWORD session = 0, pid = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    if (const HWND shell = GetShellWindow(); shell != nullptr) {
        GetWindowThreadProcessId(shell, &pid);
    }
    if (pid == 0) {
        // sihost.exe runs for every user at a desktop, whichever shell they use
        for (const std::wstring_view name : {L"explorer.exe", L"wincpp-taskbar.exe", L"wincpp-desktop.exe", L"sihost.exe"}) {
            for (const ProcessInfo& process : list_processes()) {
                DWORD its = 0;
                if (iequals(process.exe, name) && ProcessIdToSessionId(process.pid, &its) && its == session) {
                    pid = process.pid;
                    break;
                }
            }
            if (pid != 0) {
                break;
            }
        }
    }
    return wil::unique_handle(pid != 0 ? OpenProcess(PROCESS_CREATE_PROCESS, FALSE, pid) : nullptr);
}

} // namespace

bool explorer_has_taskbar() {
    for (HWND h = FindWindowExW(nullptr, nullptr, L"Shell_TrayWnd", nullptr); h != nullptr; h = FindWindowExW(nullptr, h, L"Shell_TrayWnd", nullptr)) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        const wil::unique_process_handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
        wchar_t path[MAX_PATH] = {};
        DWORD size = MAX_PATH;
        if (process && QueryFullProcessImageNameW(process.get(), 0, path, &size)) {
            const std::wstring_view name(path, size);
            constexpr std::wstring_view kExplorer = L"\\explorer.exe";
            if (name.size() > kExplorer.size() &&
                CompareStringOrdinal(name.data() + name.size() - kExplorer.size(), static_cast<int>(kExplorer.size()), kExplorer.data(), static_cast<int>(kExplorer.size()), TRUE) == CSTR_EQUAL) {
                return true;
            }
        }
    }
    return false;
}

std::optional<unsigned long> run_as_desktop_user(std::wstring command, const std::filesystem::path& folder, bool wait) {
    // a program holds the folder it starts in, and so does every program it starts: never one somebody may remove
    wchar_t system[MAX_PATH] = {};
    const UINT known = GetSystemDirectoryW(system, MAX_PATH);
    const std::filesystem::path where = !folder.empty() || known == 0 || known >= MAX_PATH ? folder : std::filesystem::path(system);
    std::vector<std::byte> buffer;
    LPPROC_THREAD_ATTRIBUTE_LIST list = nullptr;
    const auto free_list = wil::scope_exit([&] {
        if (list != nullptr) {
            DeleteProcThreadAttributeList(list);
        }
    });
    wil::unique_handle parent;
    HANDLE handle = nullptr;
    if (is_elevated()) {
        parent = plain_parent();
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        if (!parent || size == 0) {
            return std::nullopt;
        }
        buffer.resize(size);
        const auto made = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
        if (!InitializeProcThreadAttributeList(made, 1, 0, &size)) {
            return std::nullopt;
        }
        list = made;
        handle = parent.get();
        if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_PARENT_PROCESS, &handle, sizeof(handle), nullptr, nullptr)) {
            return std::nullopt;
        }
    }
    STARTUPINFOEXW start = {};
    start.StartupInfo.cb = sizeof(start);
    start.lpAttributeList = list;
    wil::unique_process_information process;
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT, nullptr,
            where.empty() ? nullptr : where.c_str(), &start.StartupInfo, &process)) {
        return std::nullopt;
    }
    DWORD code = 0;
    if (wait && (WaitForSingleObject(process.hProcess, INFINITE) != WAIT_OBJECT_0 || !GetExitCodeProcess(process.hProcess, &code))) {
        return std::nullopt;
    }
    return static_cast<unsigned long>(code);
}

Result<Captured> run_captured(const std::filesystem::path& exe, std::wstring_view args) {
    SECURITY_ATTRIBUTES inherit = {sizeof(inherit), nullptr, TRUE};
    wil::unique_handle read, write;
    if (!CreatePipe(&read, &write, &inherit, 0) || !SetHandleInformation(read.get(), HANDLE_FLAG_INHERIT, 0)) {
        return io_error(exe.native(), GetLastError());
    }
    const wil::unique_hfile nothing(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr));
    std::wstring command = L"\"" + exe.native() + L"\" " + std::wstring(args);
    STARTUPINFOW startup = {};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = nothing.get();
    startup.hStdOutput = write.get();
    startup.hStdError = write.get();
    wil::unique_process_information process;
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process)) {
        return io_error(exe.native(), GetLastError());
    }
    write.reset(); // ours; the pipe ends when the program closes its own
    Captured out;
    char buffer[4096];
    DWORD got = 0;
    while (ReadFile(read.get(), buffer, sizeof(buffer), &got, nullptr) && got != 0) {
        if (out.output.size() < (64U << 10)) {
            out.output.append(buffer, got); // the rest is read and dropped, so the program never waits on a full pipe
        }
    }
    DWORD code = 0;
    if (WaitForSingleObject(process.hProcess, INFINITE) != WAIT_OBJECT_0 || !GetExitCodeProcess(process.hProcess, &code)) {
        return io_error(exe.native(), GetLastError());
    }
    out.code = code;
    return out;
}

std::optional<int> start_from_task(std::wstring_view arguments, std::wstring_view options) {
    while (!arguments.empty() && (arguments.front() == L' ' || arguments.front() == L'\t')) {
        arguments.remove_prefix(1);
    }
    while (!arguments.empty() && (arguments.back() == L' ' || arguments.back() == L'\t')) {
        arguments.remove_suffix(1);
    }
    if (arguments != L"--task") {
        return std::nullopt;
    }
    const std::wstring exe = exe_path().native();
    std::wstring line = L"\"" + exe + L"\"";
    if (!options.empty()) {
        line += L' ';
        line += options;
    }
    STARTUPINFOW startup = {sizeof(startup)};
    wil::unique_process_information made;
    return CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &made) ? 0 : 1;
}

std::size_t kill_processes(std::wstring_view exe_name) {
    std::size_t ended = 0;
    for (const ProcessInfo& process : list_processes()) {
        if (!iequals(process.exe, exe_name) || process.pid == GetCurrentProcessId()) {
            continue;
        }
        const wil::unique_process_handle handle(OpenProcess(PROCESS_TERMINATE, FALSE, process.pid));
        if (handle && TerminateProcess(handle.get(), 1)) {
            ++ended;
        }
    }
    return ended;
}

} // namespace wincpp
