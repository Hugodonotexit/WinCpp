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

} // namespace wincpp::tasks
