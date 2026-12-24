// Processes: who runs, with which rights, and starting this program again elevated.
#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <wincpp/result.h>

namespace wincpp {

struct ProcessInfo {
    unsigned long pid = 0;
    unsigned long parent = 0;
    std::wstring exe; // file name only, the long one also when it was started by its short path
};

std::vector<ProcessInfo> list_processes();
/// Whether a process with this exe name (any case) is running.
bool process_running(std::wstring_view exe_name);
/// Whether this process has administrator rights (an elevated token).
bool is_elevated() noexcept;
/// Starts this exe again through UAC with `args`. False when the user said no or the start failed.
bool relaunch_elevated(std::wstring_view args);
/// Starts `exe` with `args` (already quoted where needed), without a window, and waits for it. The value is its exit code.
Result<unsigned long> run_and_wait(const std::filesystem::path& exe, std::wstring_view args);
struct Captured {
    unsigned long code = 0;
    std::string output; // what the program wrote to its output and error streams, at most 64 KB
};
/// The same, without a window, keeping what the program printed.
Result<Captured> run_captured(const std::filesystem::path& exe, std::wstring_view args);
/// Starts a command line with the rights of the user at the desktop, not with this process's administrator
/// rights: as a child of the shell, or of a program that stands in for it. `folder` is where it starts (empty:
/// the Windows system folder). The value is its exit code when `wait`, 0 otherwise; nothing when it did not start, also when this
/// process is elevated and no such program runs: started from here it would run as administrator.
std::optional<unsigned long> run_as_desktop_user(std::wstring command, const std::filesystem::path& folder, bool wait);
/// A sign-in task (tasks::create_user_logon) runs `<exe> --task`. For those arguments this starts the program
/// again with `options` in their place and gives the exit code for the caller to end with: the task is through
/// at once, so ending it in Task Scheduler ends nothing. No value for any other arguments.
std::optional<int> start_from_task(std::wstring_view arguments, std::wstring_view options = {});
/// Ends every process with this exe name (any case). The value is how many were ended.
std::size_t kill_processes(std::wstring_view exe_name);
/// Whether Explorer shows its taskbar, as it does when it is the shell: ours has a window of the same class, so whose it is counts.
[[nodiscard]] bool explorer_has_taskbar();

} // namespace wincpp
