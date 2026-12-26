// Installed programs as the registry lists them: which entries are programs a user can remove, how they are
// shown, and how an uninstall command is taken apart so that it can be started without a shell. Also what winget,
// Microsoft's package tool, is asked and what it answers.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wincpp::settings {

/// One key under ...\CurrentVersion\Uninstall, as read.
struct RawApp {
    std::wstring key; // the key's own name
    std::wstring name, publisher, version, uninstall, parent;
    std::uint32_t size_kb = 0;
    bool system_component = false, per_user = false;
    std::wstring icon{}, modify{}; // DisplayIcon, ModifyPath
    bool windows_installer = false, no_modify = false, no_repair = false, no_remove = false;
};

struct App {
    std::wstring name, publisher, version, uninstall; // the last is empty when the program is registered as one that stays
    std::uint32_t size_kb = 0;
    bool per_user = false;
    std::wstring icon{}; // DisplayIcon: a file, perhaps quoted, perhaps with ",number" after it
    std::wstring change{}, repair{}; // the commands for it; empty when the program offers none
    bool operator==(const App&) const = default;
};

/// The programs to show, by name: entries with a name and an uninstall command that are no system components
/// and no updates of another entry. A program listed twice (64- and 32-bit views) appears once.
std::vector<App> installed_apps(std::vector<RawApp> raw);

/// "1.2.3 · Publisher · 45 MB", leaving out what is not known.
std::wstring app_details(const App& app, wchar_t point);

struct IconPlace {
    std::wstring file;
    int index = 0;
    bool operator==(const IconPlace&) const = default;
};
/// Where a DisplayIcon points. Nothing for an empty one, and for one on another computer: a program that is
/// switched off there would hold up the window.
std::optional<IconPlace> split_icon(std::wstring_view text);

struct Command {
    std::wstring exe, arguments;
    bool operator==(const Command&) const = default;
};
/// An uninstall command as its program and the rest: `"C:\x y\un.exe" /S`, `C:\x\un.exe /S`, `MsiExec.exe /X{...}`.
/// An unquoted path with spaces is cut at the first ".exe". Nothing when no program can be told.
std::optional<Command> split_command(std::wstring_view command);

// ---- Store apps ----

struct StoreApp {
    std::wstring name, publisher, version, package, id; // the package's full name, and the app's id in the shell
    bool operator==(const StoreApp&) const = default;
};
/// Packages Windows does not let go, or cannot do without: the Store, its installer, Windows Security.
bool store_app_stays(std::wstring_view package_name) noexcept;

// ---- winget ----

struct Package {
    std::wstring name, id, version;
    bool operator==(const Package&) const = default;
};
/// The arguments for a search. Nothing when there is too little to search for.
std::optional<std::wstring> search_arguments(std::wstring_view typed);
/// The arguments for installing the package with this id. Nothing for a text that is no id.
std::optional<std::wstring> install_arguments(std::wstring_view id);
/// The packages in winget's table. Its headings are in the user's language, so the column of the ids is told by
/// what stands in it. Of a program with a package per language only the first is taken.
std::vector<Package> found_packages(std::string_view output);

enum class Install { done, restart, already, cancelled, failed };
/// What winget's exit code means.
Install install_result(unsigned long code) noexcept;

} // namespace wincpp::settings
