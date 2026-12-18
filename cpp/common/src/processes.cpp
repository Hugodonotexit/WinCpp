#include <wincpp/processes.h>

#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>

#include <wil/resource.h>

#include <wincpp/files.h>
#include <wincpp/utf16.h>

namespace wincpp {

std::vector<ProcessInfo> list_processes() {
    std::vector<ProcessInfo> out;
    const wil::unique_tool_help_snapshot snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!snapshot) {
        return out;
    }
    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot.get(), &entry); more; more = Process32NextW(snapshot.get(), &entry)) {
        out.push_back(ProcessInfo{entry.th32ProcessID, entry.th32ParentProcessID, entry.szExeFile});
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

} // namespace wincpp
