// Scheduled tasks through the Task Scheduler COM API, without schtasks.exe. A task is named by its full path (\Folder\Name).
#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <wincpp/result.h>

namespace wincpp::tasks {

/// The full paths of every task this user may see, hidden ones included.
Result<std::vector<std::wstring>> list();
/// The task's own enabled flag. No value when there is no such task.
Result<std::optional<bool>> enabled(std::wstring_view path);
Result<void> set_enabled(std::wstring_view path, bool on);
/// A task that is not there is already removed.
Result<void> remove(std::wstring_view path);
/// Removes the task folder if nothing is left in it; leaves any other alone. Never the root.
void remove_folder_if_empty(std::wstring_view folder);

struct Weekly {
    std::wstring path; // \Folder\Name; the folder is created
    std::wstring exe;
    std::wstring arguments;
    int hour = 12; // on Sundays; run at the next start when the PC was off
};
/// Registers a weekly task that runs as the current user with the highest rights that user has.
Result<void> create_weekly(const Weekly& task);

struct AtLogon {
    std::wstring path; // \Folder\Name; the folder is created
    std::wstring exe;
    std::wstring arguments;
};
/// Registers a task that runs as SYSTEM whenever a user signs in, with no time limit, one instance at a time,
/// started again up to three times when it fails. Needs administrator rights.
Result<void> create_system_logon(const AtLogon& task);
/// Registers a task that starts the program for whoever signs in, in that session, with that user's ordinary
/// rights and at normal priority, at the moment of the sign-in: long before Windows comes to its `Run` list.
/// What the program starts lives on when it ends or when the task is removed. Needs administrator rights.
Result<void> create_user_logon(const AtLogon& task);
/// Starts the task now.
Result<void> run(std::wstring_view path);
/// Ends the task's running instances. A task that is not there has nothing to stop.
Result<void> stop(std::wstring_view path);

} // namespace wincpp::tasks
