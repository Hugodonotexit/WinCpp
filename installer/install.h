// What each component changes in Windows and how that is undone. Every change goes through the component's journal
// (common/journal.h): the old state is written down first, uninstall plays it back.
// The functions take a Layout so that the tests install into a temporary folder and a test registry key.
#pragma once
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <wincpp/result.h>
#include <wincpp/text.h>

namespace wincpp::installer {

struct Component {
    std::wstring_view id; // the name on the command line
    std::wstring_view exe; // empty: no program, only settings of Windows (gamerecording, windowsstart, windowssearch)
    Text about;
    constexpr bool has_program() const noexcept { return !exe.empty(); }
};

std::span<const Component> components() noexcept;
const Component* find_component(std::wstring_view id) noexcept;
/// Programs earlier versions installed and this one no longer has. They are never offered; where one is installed
/// still, the next install or the first update check of this version removes it (refresh_starts).
std::span<const Component> retired() noexcept;
const Component* find_retired(std::wstring_view id) noexcept;

struct Layout {
    std::filesystem::path source; // where the exes to install lie: the installer's own folder
    std::filesystem::path root; // %ProgramFiles%\WinCpp
    std::wstring app_paths; // the registry key under which Windows looks exe names up (Win+R, `start`)
    std::wstring exe_options; // "Image File Execution Options": a Debugger value there starts another exe in a program's place
    std::wstring blocked_menu; // the user's list of right-click menu extensions Windows skips; wincpp-settings adds to it
    std::wstring run_key; // "Run": the programs Windows starts for every user who signs in
    std::wstring classes; // the user's file classes: what opens a folder or a drive is said there
    std::filesystem::path start_menu; // "Programs" of the Start menu for all users: Start lists its shortcuts
    bool live = false; // the real system: running copies of a program are ended before its file is replaced or removed
    std::wstring winlogon_key; // "Winlogon": its value "Shell" names the program Windows starts as the shell at sign-in
    std::wstring game_store, game_capture; // the user's two keys that say whether Windows records games
    std::wstring user_run; // the user's own "Run" list: Settings puts its night light there
    std::wstring explorer_advanced; // the user's Explorer settings: whether Windows shows its own snap bar is one of them
    std::wstring links; // the key that says what opens "wincpp:" links, for every user: the extension store's Install button

    static constexpr const wchar_t* kSnapBar = L"EnableSnapBar"; // in explorer_advanced; not there: on

    /// In Program Files on purpose: the elevated uninstall replays the journal, so a file a user could edit
    /// would be a way to write any HKLM value.
    std::filesystem::path journal(const Component& c) const;
    std::filesystem::path target(const Component& c) const;
    std::wstring app_path_key(const Component& c) const;
    /// The key through which Windows' own Task Manager (Ctrl+Shift+Esc) is handed to ours.
    std::wstring task_manager_key() const;
    /// The key that says a program of Windows is to stay off (`windowsstart`, `windowssearch`): its value "Debugger"
    /// names a program that shows nothing and ends. Windows does not heed it for these two, which it starts as Store
    /// apps; our taskbar does, and ends them (apps/taskbar/main.cpp).
    std::wstring kept_off_key(const Component& c) const;
    /// The Start menu shortcut of a program with a window, named in the current language ("WinCpp\Task Manager.lnk").
    /// Nothing for the programs that work in the background or on the command line.
    std::optional<std::filesystem::path> shortcut(const Component& c) const;
    /// The keys that say which program opens a folder, a drive and the shell's other folders, when another program
    /// asks Windows to ("Reveal in File Explorer", a folder on a desktop, Win+R), and what `files` writes there.
    /// Programs ask in three ways: "open", "explore", and for a new window without a folder.
    struct FolderCommand {
        std::wstring key, command;
    };
    std::vector<FolderCommand> folder_commands(const Component& files) const;
    /// The switches of Windows' game recording, as (key, value). While they are on, Windows calls Xbox Game Bar when a
    /// game starts, and where that app was removed it asks for one instead: "Pick an app".
    std::vector<std::pair<std::wstring, std::wstring>> game_recording() const;
    /// What `openwith` writes for the user: a file no program is registered for opens in our picker, and the links of
    /// Xbox Game Bar end there quietly. `links` false: without those, where a program for them is installed.
    struct ClassValue {
        std::wstring key, name, value;
    };
    std::vector<ClassValue> open_with_values(const Component& openwith, bool game_links) const;
    /// What `settings` writes under `links`.
    std::vector<ClassValue> link_values(const Component& settings) const;
    /// The scheduled task that runs the search index server as SYSTEM. Only made on the real system.
    static constexpr wchar_t kSearchTask[] = L"\\WinCpp\\Search index";
    static constexpr wchar_t kTaskbarRun[] = L"WinCppTaskbar";
    static constexpr wchar_t kShellRun[] = L"WinCppShell";
    static constexpr wchar_t kUpdateTask[] = L"\\WinCpp\\Update";
    /// The scheduled tasks that start the taskbar and the programs that wait in the background at the moment of a
    /// sign-in, as the user who signs in. Not the `Run` list: Windows comes to it only when Explorer is through
    /// with its own start, which can be most of a minute, and Task Manager shows it as startup programs. Only
    /// made on the real system.
    static constexpr wchar_t kTaskbarTask[] = L"\\WinCpp\\Taskbar";
    static constexpr wchar_t kClipTask[] = L"\\WinCpp\\Clipboard history";
    static constexpr wchar_t kSnapTask[] = L"\\WinCpp\\Window snapping";
    static constexpr wchar_t kSwitchTask[] = L"\\WinCpp\\Window switcher";
    static constexpr wchar_t kVolumeTask[] = L"\\WinCpp\\Volume bar";
    /// The values under run_key through which versions up to 0.2.1 started these programs; an install removes them.
    static constexpr wchar_t kClipRun[] = L"WinCppClip";
    static constexpr wchar_t kSnapRun[] = L"WinCppSnap";
    static constexpr wchar_t kSwitchRun[] = L"WinCppSwitch";
};
Layout system_layout();

/// What install() would do, one line per step, in the current language.
std::vector<std::wstring> plan(const Component& c, const Layout& layout);
bool is_installed(const Component& c, const Layout& layout);
/// Installed by an earlier version that wrote less: an update swaps files only, so what is missing comes with the
/// next install.
bool behind(const Component& c, const Layout& layout);
/// A first install that fails is rolled back; an update that fails leaves the journal for a retry or an uninstall.
Result<void> install(const Component& c, const Layout& layout);
/// What stands in Winlogon's "Shell" value for this exe: its short path, which has no spaces, and where the drive
/// keeps none the path as it is. Not in quotes: Windows hands the value on as a command line as it stands.
std::wstring shell_command(const std::filesystem::path& exe);
/// Brings the sign-in entries of every installed component to what this version writes: an update swaps files
/// only. The first call writes what is missing, a later one takes away what an older version wrote in its place.
/// The programs of retired() go here as well.
void refresh_starts(const Layout& layout);
Result<void> uninstall(const Component& c, const Layout& layout);

/// WinRust's folder under `program_files` when it holds an install. WinCpp refuses to install next to it.
std::optional<std::filesystem::path> winrust_dir(const std::filesystem::path& program_files);

/// Starts a system restore point; the value is its sequence number for end_restore_point().
/// Fails when System Restore is off or Windows made a point in the last 24 hours: the caller warns and goes on.
Result<long long> begin_restore_point(std::wstring_view description);
void end_restore_point(long long sequence);

} // namespace wincpp::installer
