// Installed programs as the registry lists them: which entries are programs a user can remove, how they are
// shown, and how an uninstall command is taken apart so that it can be started without a shell.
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
};

struct App {
    std::wstring name, publisher, version, uninstall;
    std::uint32_t size_kb = 0;
    bool per_user = false;
    bool operator==(const App&) const = default;
};

/// The programs to show, by name: entries with a name and an uninstall command that are no system components
/// and no updates of another entry. A program listed twice (64- and 32-bit views) appears once.
std::vector<App> installed_apps(std::vector<RawApp> raw);

/// "1.2.3 · Publisher · 45 MB", leaving out what is not known.
std::wstring app_details(const App& app, wchar_t point);

struct Command {
    std::wstring exe, arguments;
    bool operator==(const Command&) const = default;
};
/// An uninstall command as its program and the rest: `"C:\x y\un.exe" /S`, `C:\x\un.exe /S`, `MsiExec.exe /X{...}`.
/// An unquoted path with spaces is cut at the first ".exe". Nothing when no program can be told.
std::optional<Command> split_command(std::wstring_view command);

} // namespace wincpp::settings
