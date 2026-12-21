// wincpp-shell: the shell in Explorer's place. It starts the WinCpp taskbar and desktop and guards the session after.
//
// wincpp-shell             Installed, Windows starts it at sign-in as the shell (Winlogon's "Shell" value), and
//                          Explorer's taskbar and desktop never come up. It starts wincpp-desktop --desktop and
//                          wincpp-taskbar --replace, and then, apart from itself, the programs Explorer would have
//                          started: the `Run` and `RunOnce` lists and the Startup folders, without what Task Manager
//                          has switched off (signin.cpp). From then on it looks every two seconds: a taskbar or
//                          desktop of ours that went away is started again, and when that does not help, Explorer.
//                          Started while Explorer is the shell (right after an install, or by hand), it starts the
//                          desktop, waits until it and the WinCpp taskbar are on screen, and only then ends that
//                          Explorer; if they do not come within half a minute, the desktop is closed again and
//                          Explorer stays. When Explorer is back by any way, our desktop steps aside.
// wincpp-shell --dry-run F writes into the file F what it would start at a sign-in, a line each, and changes
//                          nothing.
// wincpp-shell --restore   starts Explorer if no shell is running, and does nothing else. The installer runs it on
//                          uninstall.
// wincpp-shell --guard N   started by the first copy, never by hand: waits for process N (that copy) to end, and if
//                          no shell is left then and no new copy runs, starts Explorer. The first copy starts a new
//                          guard when its guard ends, so ending either one in Task Manager leaves the session guarded.
//
// It depends on one setting, the installer's "Shell" value, and writes one value, for seconds and only to bring
// Explorer back (start_explorer), and one key that ends with the session (mark_lists_run). Windows' own rule stays as it is: a shell that crashes is started again by
// Windows (AutoRestartShell), which finds the programs of the sign-in started already. Explorer is ended with exit
// code 1, which Windows takes as "ended on purpose". Folder windows of Explorer are other processes and are left
// alone.

#include <filesystem>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <windows.h>

#include <wil/resource.h>

#include <wincpp/files.h>
#include <wincpp/processes.h>
#include <wincpp/registry.h>
#include <wincpp/shellmarks.h>
#include <wincpp/utf16.h>

#include "deskcore.h"
#include "signin.h"

using namespace wincpp;
namespace dk = wincpp::desktop;

namespace {

/// A window of the class that carries the mark: a preview of the taskbar or the desktop does not count.
HWND marked(const wchar_t* window_class, const wchar_t* mark) {
    for (HWND found = FindWindowExW(nullptr, nullptr, window_class, nullptr); found != nullptr; found = FindWindowExW(nullptr, found, window_class, nullptr)) {
        if (GetPropW(found, mark) != nullptr) {
            return found;
        }
    }
    return nullptr;
}

bool taskbar_up() {
    return marked(shellmarks::kTaskbarClass, shellmarks::kTaskbarMark) != nullptr;
}

HWND our_desktop() {
    return marked(shellmarks::kDesktopClass, shellmarks::kDesktopMark);
}

std::filesystem::path explorer_exe() {
    wchar_t windows[MAX_PATH] = {};
    const UINT n = GetWindowsDirectoryW(windows, MAX_PATH);
    return n > 0 && n < MAX_PATH ? std::filesystem::path(windows) / L"explorer.exe" : std::filesystem::path();
}

/// The process behind the shell's desktop window, opened only when it is Windows' own explorer.exe.
wil::unique_process_handle shell_explorer(DWORD access) {
    const HWND desktop = GetShellWindow();
    DWORD id = 0;
    if (desktop == nullptr || GetWindowThreadProcessId(desktop, &id) == 0 || id == 0) {
        return {};
    }
    wil::unique_process_handle process(OpenProcess(access | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id));
    wchar_t image[MAX_PATH] = {};
    DWORD size = MAX_PATH;
    if (!process || !QueryFullProcessImageNameW(process.get(), 0, image, &size)) {
        return {};
    }
    std::error_code ec;
    const std::filesystem::path own = explorer_exe();
    return !own.empty() && std::filesystem::equivalent(image, own, ec) ? std::move(process) : wil::unique_process_handle();
}

bool explorer_is_shell() {
    return static_cast<bool>(shell_explorer(0));
}

bool start(const std::filesystem::path& exe, std::wstring_view arguments) {
    std::wstring line = L"\"" + exe.native() + L"\"";
    if (!arguments.empty()) {
        line += L' ';
        line += arguments;
    }
    STARTUPINFOW startup = {sizeof(startup)};
    wil::unique_process_information made;
    return CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &made) != FALSE;
}

std::filesystem::path app_runtime_exe() {
    wchar_t system[MAX_PATH] = {};
    const UINT length = GetSystemDirectoryW(system, MAX_PATH);
    return length > 0 && length < MAX_PATH ? std::filesystem::path(system) / L"ShellAppRuntime.exe" : std::filesystem::path();
}

/// Windows' host for Store apps in this session, opened with `access`: by its name and by where its file lies.
std::vector<wil::unique_process_handle> app_runtimes(DWORD access) {
    std::vector<wil::unique_process_handle> out;
    const std::filesystem::path runtime = app_runtime_exe();
    DWORD here = 0;
    if (runtime.empty() || !ProcessIdToSessionId(GetCurrentProcessId(), &here)) {
        return out;
    }
    for (const ProcessInfo& one : list_processes()) {
        DWORD session = 0;
        if (!iequals(one.exe, L"ShellAppRuntime.exe") || !ProcessIdToSessionId(one.pid, &session) || session != here) {
            continue;
        }
        wil::unique_process_handle process(OpenProcess(access | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, one.pid));
        wchar_t image[MAX_PATH] = {};
        DWORD size = MAX_PATH;
        std::error_code ec;
        if (process && QueryFullProcessImageNameW(process.get(), 0, image, &size) && std::filesystem::equivalent(image, runtime, ec)) {
            out.push_back(std::move(process));
        }
    }
    return out;
}

/// Windows' host for Store apps (see start_app_runtime) takes the shell's place while it runs: it owns the desktop
/// window Windows asks for. An Explorer started beside it finds a shell there and shows no taskbar and no desktop,
/// so the screen stays black. It is ended, in this session only, before Explorer is asked back.
void end_app_runtime() {
    for (const wil::unique_process_handle& process : app_runtimes(PROCESS_TERMINATE | SYNCHRONIZE)) {
        if (TerminateProcess(process.get(), 0)) {
            WaitForSingleObject(process.get(), 3000);
        }
    }
    for (int i = 0; i < 20 && GetShellWindow() != nullptr && !explorer_is_shell(); ++i) {
        Sleep(100); // its desktop window goes a moment after the process
    }
}

constexpr wchar_t kWinlogon[] = LR"(\Software\Microsoft\Windows NT\CurrentVersion\Winlogon)";

/// The "Shell" value Windows goes by for this user: the user's own before the machine's.
std::optional<std::wstring> shell_value() {
    for (const std::wstring_view hive : {std::wstring_view(L"HKCU"), std::wstring_view(L"HKLM")}) {
        const auto value = reg_read(std::wstring(hive) + kWinlogon, L"Shell");
        if (value && value.value()) {
            if (auto text = reg_as_string(*value.value()); text && !text->empty()) {
                return text;
            }
        }
    }
    return std::nullopt;
}

/// Windows starts this program as the shell at sign-in.
bool registered_shell() {
    const auto value = shell_value();
    if (!value) {
        return false;
    }
    std::error_code ec;
    return std::filesystem::equivalent(dk::shell_program(*value), exe_path(), ec);
}

bool start_explorer() {
    const std::filesystem::path exe = explorer_exe();
    if (exe.empty()) {
        return false;
    }
    end_app_runtime();
    if (!registered_shell()) {
        return start(exe, {}); // with no shell running, Explorer makes itself the shell
    }
    // Explorer started while another program is named as the shell may open a folder window and nothing more. For
    // the seconds of its start the user's own "Shell" value, which goes before the machine's and needs no
    // administrator, names Explorer; it is taken away again whatever comes of it, so the next sign-in is ours. A
    // user who has such a value already keeps it.
    const std::wstring key = std::wstring(L"HKCU") + kWinlogon;
    const auto own = reg_read(key, L"Shell");
    const bool lent = own && !own.value() && reg_write(key, L"Shell", reg_sz(L"explorer.exe"));
    const auto back = wil::scope_exit([&] {
        if (lent) {
            (void)reg_delete_value(key, L"Shell");
        }
    });
    if (!start(exe, {})) {
        return false;
    }
    for (int i = 0; i < 100 && !explorer_is_shell(); ++i) {
        Sleep(100);
    }
    return true;
}

/// The host below carries Explorer's own code for the `Run` lists and goes through them at its start, over half a
/// minute and without asking Task Manager's switches: every program came a second time, and those switched off
/// came too. It leaves them alone in a session that carries Explorer's mark for "the lists were run", a key that
/// ends with the session. Explorer made it where it was the shell first; here it is made for it. True when it is there.
bool mark_lists_run() {
    DWORD session = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &session)) {
        return false;
    }
    const std::wstring key = LR"(Software\Microsoft\Windows\CurrentVersion\Explorer\SessionInfo\)" + std::to_wstring(session) + L"\\RunStuffHasBeenRun";
    wil::unique_hkey made;
    return RegCreateKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, nullptr, REG_OPTION_VOLATILE, KEY_READ, nullptr, &made, nullptr) == ERROR_SUCCESS;
}

/// Store apps (Snipping Tool, Calculator, Windows' own Settings) are started through services Explorer hosts while
/// it is the shell; without them their start ends in "class not registered" and a process without a window.
/// Windows has a small host for exactly this, for machines whose shell is not Explorer: it is started once Explorer's
/// shell is gone, and left alone where it runs already. Not started where the mark above cannot be made: the
/// programs a user switched off stay off.
void start_app_runtime() {
    const std::filesystem::path runtime = app_runtime_exe();
    if (runtime.empty() || GetShellWindow() != nullptr || process_running(L"ShellAppRuntime.exe")) {
        return;
    }
    std::error_code ec;
    if (std::filesystem::exists(runtime, ec) && mark_lists_run()) {
        (void)start(runtime, {});
    }
}

/// The host holds some 40 MB and is asked for something only when a Store app starts. It cannot be started for
/// that moment alone: any program may start a Store app (a picture opened from a browser, a settings link), and
/// Windows tells nobody beforehand. So it stays, and the memory it has not touched lately is handed back to Windows;
/// what it needs again comes back by itself.
void rest_app_runtime() {
    for (const wil::unique_process_handle& process : app_runtimes(PROCESS_SET_QUOTA)) {
        SetProcessWorkingSetSize(process.get(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
    }
}

/// Installed, each program has its own folder; in a build folder they lie side by side.
std::filesystem::path sibling(const wchar_t* folder, const wchar_t* exe) {
    const std::filesystem::path here = exe_path().parent_path();
    std::error_code ec;
    for (const std::filesystem::path& candidate : {here.parent_path() / folder / exe, here / exe}) {
        if (std::filesystem::exists(candidate, ec)) {
            return candidate;
        }
    }
    return {};
}

std::filesystem::path desktop_exe() {
    return sibling(L"desktop", L"wincpp-desktop.exe");
}

/// Starts whichever of our two is not on screen. A second start of one that is only slow ends by itself.
void start_missing() {
    if (our_desktop() == nullptr) {
        if (const std::filesystem::path desktop = desktop_exe(); !desktop.empty()) {
            (void)start(desktop, L"--desktop");
        }
    }
    if (!taskbar_up()) {
        if (const std::filesystem::path taskbar = sibling(L"taskbar", L"wincpp-taskbar.exe"); !taskbar.empty()) {
            (void)start(taskbar, L"--replace");
        }
    }
}

/// As the shell Windows started: there is no Explorer to wait for. True when both of ours came up.
bool bring_up() {
    start_missing();
    for (int tenths = 0;; ++tenths) {
        if (dk::shell_step(taskbar_up(), our_desktop() != nullptr, tenths / 10) != dk::ShellStep::wait) {
            return taskbar_up() && our_desktop() != nullptr;
        }
        Sleep(100);
    }
}

void close_our_desktop() {
    if (const HWND desktop = our_desktop()) {
        PostMessageW(desktop, WM_CLOSE, 0, 0);
    }
}

/// Explorer stays the shell until both of ours are up. True when it was ended.
bool take_over() {
    const std::filesystem::path desktop = desktop_exe();
    if (desktop.empty() || !start(desktop, L"--desktop")) {
        return false;
    }
    for (int tenths = 0;; ++tenths) {
        switch (dk::shell_step(taskbar_up(), our_desktop() != nullptr, tenths / 10)) {
        case dk::ShellStep::give_up:
            close_our_desktop(); // only the one this program asked for; a taskbar that came half way has its own watchdog
            return false;
        case dk::ShellStep::take_over: {
            // exit code 1: Windows starts a shell again only after one that ended otherwise
            const wil::unique_process_handle explorer = shell_explorer(PROCESS_TERMINATE);
            return explorer && TerminateProcess(explorer.get(), 1) != FALSE;
        }
        case dk::ShellStep::wait:
            break;
        }
        Sleep(100);
    }
}

/// The name the first copy holds.
constexpr wchar_t kOnly[] = L"Local\\WinCppShell";
/// Marks the session: the programs of the sign-in were started, or were Explorer's to start. The table it stands
/// in ends with the session.
constexpr wchar_t kSigninMark[] = L"WinCppShellSignin";

/// The second copy, which watches this one.
wil::unique_process_handle start_guard() {
    const std::filesystem::path self = exe_path();
    std::wstring line = L"\"" + self.native() + L"\" --guard " + std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW startup = {sizeof(startup)};
    wil::unique_process_information made;
    if (!CreateProcessW(self.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &made)) {
        return {};
    }
    return wil::unique_process_handle(std::exchange(made.hProcess, nullptr));
}

int guard(unsigned long id) {
    const wil::unique_process_handle watched(OpenProcess(SYNCHRONIZE, FALSE, id));
    if (watched) {
        WaitForSingleObject(watched.get(), INFINITE);
    }
    Sleep(3000); // at sign-out both copies are ended: this one does not get this far
    // the first copy is gone, by a crash or by a hand in Task Manager. With Explorer as the shell nothing is
    // missing; without it nobody is left to notice a taskbar that goes away, so the session goes back to Explorer
    if (!explorer_is_shell()) {
        // a new copy holds the name already: Windows started its shell again, or the installer the new version
        if (const wil::unique_mutex_nothrow again(OpenMutexW(SYNCHRONIZE, FALSE, kOnly)); again) {
            return 0;
        }
        close_our_desktop();
        return start_explorer() ? 0 : 1;
    }
    return 0;
}

/// The exe name of the process that started this one; nothing when it runs no more.
std::optional<std::wstring> parent_exe() {
    const std::vector<ProcessInfo> all = list_processes();
    const DWORD self = GetCurrentProcessId();
    for (const ProcessInfo& one : all) {
        if (one.pid == self) {
            for (const ProcessInfo& other : all) {
                if (other.pid == one.parent && other.pid != self) {
                    return other.exe;
                }
            }
        }
    }
    return std::nullopt;
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR arguments, _In_ int) {
    const std::wstring_view rest = arguments != nullptr ? arguments : L"";
    if (rest == L"--restore") {
        return explorer_is_shell() || start_explorer() ? 0 : 1;
    }
    if (const auto watched = dk::guarded_process(rest)) {
        return guard(*watched);
    }
    if (constexpr std::wstring_view kDry = L"--dry-run "; rest.starts_with(kDry)) {
        std::wstring text = std::wstring(L"registered as the shell: ") + (registered_shell() ? L"yes" : L"no") + L"\n";
        for (const dk::SigninProgram& one : dk::signin_programs()) {
            text += one.kind == dk::SigninProgram::once ? L"once  " : one.kind == dk::SigninProgram::file ? L"file  " : L"run   ";
            text += one.entry.name + L"  =  " + one.entry.command + L"\n";
        }
        return write_file_atomic(std::filesystem::path(rest.substr(kDry.size())), to_utf8(text)) ? 0 : 1;
    }
    if (!rest.empty()) {
        return 2;
    }
    const wil::unique_mutex_nothrow only(CreateMutexW(nullptr, FALSE, kOnly));
    if (!only || GetLastError() == ERROR_ALREADY_EXISTS) {
        return 0;
    }
    const bool registered = registered_shell();
    const bool at_signin = dk::signin_start(GlobalFindAtomW(kSigninMark) != 0, parent_exe());
    GlobalAddAtomW(kSigninMark);
    bool ours = false;
    if (registered && !explorer_is_shell()) {
        // Windows started this program as the shell, at a sign-in or again after it ended: no Explorer will come
        ours = bring_up();
        if (at_signin) {
            // after the taskbar: a program that puts an icon into the notification area looks for it at its start
            std::thread(dk::start_signin_programs).detach();
        }
    } else {
        // Neither desktop is there: Explorer was started a moment ago and is not the shell yet. Guarding at once
        // would find Explorer "back" a second later and leave it the shell for good, so it is waited for and then
        // replaced.
        for (int i = 0; i < 150 && !explorer_is_shell() && our_desktop() == nullptr; ++i) {
            Sleep(100);
        }
        // started while Explorer is not the shell and our desktop is up (this program was restarted): straight to guarding
        ours = explorer_is_shell() ? take_over() : our_desktop() != nullptr;
    }
    wil::unique_process_handle guarding = start_guard();
    unsigned looks = 0; // at Explorer's place, two seconds apart
    int restarts = 0, calm = 0; // of ours, by this program; and looks in a row with both of ours on screen
    bool given_up = false;      // Explorer was asked back while this program is named as the shell
    for (int missing = 0;;) {
        if (!guarding || WaitForSingleObject(guarding.get(), 2000) != WAIT_TIMEOUT) {
            if (guarding) {
                guarding.reset();
                Sleep(2000); // at sign-out the guard is ended first: no new one then, this copy is next
            }
            guarding = start_guard();
            if (!guarding) {
                Sleep(2000);
            }
        }
        if (explorer_is_shell()) {
            if (ours) {
                close_our_desktop(); // Explorer is back: its desktop is the one to see
                ours = false;
            }
            missing = 0;
            continue;
        }
        if (looks % 15 == 0) {
            start_app_runtime(); // at once, and every half minute: also after it ended by itself
        } else if (looks % 30 == 20) {
            rest_app_runtime(); // once a minute, never right after its start
        }
        ++looks;
        const bool up = taskbar_up() && our_desktop() != nullptr;
        if (registered && up) {
            ours = true; // also one that came late, or that the user started by hand after Explorer did not help
            given_up = false;
            if (++calm >= 150) {
                restarts = 0; // five minutes without a loss: the next one counts from the start again
            }
        } else if (registered) {
            calm = 0;
        }
        missing = ours && up ? 0 : missing + 1;
        if (registered && missing > 0 && !given_up && dk::may_restart(restarts)) {
            ++restarts;
            missing = 0;
            ours = true;
            start_missing(); // seen at the next look
            continue;
        }
        if (given_up) {
            // Explorer did not become the shell either. Asking it again would open folder window after folder
            // window; ours are tried again, twice a minute
            if (looks % 15 == 7) {
                start_missing();
            }
            continue;
        }
        if (dk::must_restore(false, missing)) {
            close_our_desktop();
            ours = false;
            missing = 0;
            if (!start_explorer()) {
                return 1;
            }
            Sleep(5000); // time to become the shell before the next look
            given_up = registered && !explorer_is_shell();
        }
    }
}
