// The Boost page without Windows: what each switch is, the lists of the two profiles, the profile file, and the
// rule by which the memory watch drops the cache. boostsys.cpp does what the switches say.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <wincpp/text.h>

#include "procs.h"

namespace wincpp::taskmgr::boost {

enum class Id { game, work, mem_now, mem_auto, shell, updaters, defender, ntfs, dns, background, vbs, search };
inline constexpr std::array kAll = {Id::game, Id::work, Id::mem_now, Id::mem_auto, Id::shell, Id::updaters, Id::defender, Id::ntfs, Id::dns, Id::background, Id::vbs, Id::search};

/// The name in the profile file and in a row's key.
std::wstring_view key(Id id) noexcept;
std::optional<Id> from_key(std::wstring_view key) noexcept;
Text title(Id id) noexcept;
Text what(Id id) noexcept;
/// The group of wincpp-debloat a switch stands for; nothing for the ones done here.
std::optional<std::wstring_view> debloat_group(Id id) noexcept;
/// A switch that changes how well Windows is protected: the window asks before it turns it on.
bool asks_first(Id id) noexcept;

/// A program a profile closes. `again`: the arguments it is started with when the profile ends; nullptr for a
/// helper or a packaged app, which comes back by itself.
struct Program {
    std::wstring_view name; // lower case
    const wchar_t* again;
};
/// Services a profile stops, and programs it closes. Empty for a switch that is no profile.
std::span<const std::wstring_view> profile_services(Id id) noexcept;
std::span<const Program> profile_programs(Id id) noexcept;
const Program* profile_program(Id id, std::wstring_view exe_name) noexcept;
/// The command that starts a closed program again.
std::wstring restart_command(std::wstring_view exe_path, std::wstring_view again);
/// The exe of such a command; empty when it does not start with a quoted path.
std::wstring_view command_exe(std::wstring_view command) noexcept;

/// What a profile stopped and closed, so that turning it off starts exactly that again.
struct Profile {
    Id id = Id::game;
    std::vector<std::wstring> services, commands;
    bool operator==(const Profile&) const = default;
};
inline constexpr std::string_view kProfileHead = "wincpp-profile 1\n";
/// UTF-8: the head, the profile's key, then "svc <name>" and "run <command>" lines.
std::string format_profile(const Profile& profile);
/// Nothing for a file of another version, another profile name, or a line that is neither of the two kinds.
std::optional<Profile> parse_profile(std::string_view text);

/// The Windows processes the "shell" switch keeps from starting; the first is the Start menu, the second its search.
inline constexpr std::array<std::wstring_view, 5> kShellExes = {L"StartMenuExperienceHost.exe", L"SearchHost.exe", L"Widgets.exe", L"WidgetService.exe", L"PhoneExperienceHost.exe"};
/// Whether a Debugger value is the one this switch writes (systray.exe of System32, which shows nothing and ends).
bool is_blocker(std::wstring_view debugger) noexcept;

struct Memory {
    std::uint64_t total = 0, free = 0, standby = 0; // bytes; standby: cached file data nobody holds
};
inline constexpr int kWatchSeconds = 10, kPurgeGapSeconds = 60;
/// The memory watch drops the cache when less than 5% (at least 512 MB) is free and the cache holds over 1 GB, at
/// most once a minute.
bool should_purge(const Memory& memory, std::int64_t seconds_since_last) noexcept;

enum class Status { on, off, busy, info, unavailable };
struct State {
    Status status = Status::off;
    std::wstring note; // info: what is now; unavailable: why
    bool operator==(const State&) const = default;
};
struct Words {
    std::wstring on, off, busy;
};
/// One row per switch, in the order of kAll: name, state, what it does.
std::vector<Row> rows(std::span<const State> states, const Words& words);

} // namespace wincpp::taskmgr::boost
