#include "boost.h"

#include <algorithm>
#include <limits>

#include <wincpp/utf16.h>

namespace wincpp::taskmgr::boost {

namespace {

constexpr std::wstring_view kKeys[] = {L"game", L"work", L"memnow", L"memauto", L"shell", L"updaters", L"defender", L"ntfs", L"dns", L"background", L"vbs", L"search"};
constexpr Text kTitles[] = {Text::tm_boost_game, Text::tm_boost_work, Text::tm_boost_memnow, Text::tm_boost_memauto, Text::tm_boost_shell, Text::tm_boost_updaters,
    Text::tm_boost_defender, Text::tm_boost_ntfs, Text::tm_boost_dns, Text::tm_boost_background, Text::tm_boost_vbs, Text::tm_boost_search};
constexpr Text kWhat[] = {Text::tm_boost_game_what, Text::tm_boost_work_what, Text::tm_boost_memnow_what, Text::tm_boost_memauto_what, Text::tm_boost_shell_what,
    Text::tm_boost_updaters_what, Text::tm_boost_defender_what, Text::tm_boost_ntfs_what, Text::tm_boost_dns_what, Text::tm_boost_background_what, Text::tm_boost_vbs_what, Text::tm_boost_search_what};

constexpr std::wstring_view kGameServices[] = {L"wuauserv", L"BITS", L"DoSvc", L"UsoSvc", L"Spooler", L"WSearch", L"DiagTrack", L"MapsBroker", L"WerSvc"};
constexpr Program kGamePrograms[] = {{L"onedrive.exe", L"/background"}, {L"teams.exe", nullptr}, {L"ms-teams.exe", nullptr}, {L"dropbox.exe", L"/systemstartup"},
    {L"googledrivefs.exe", L""}, {L"phoneexperiencehost.exe", nullptr}, {L"widgets.exe", nullptr}, {L"adobecollabsync.exe", nullptr}, {L"creative cloud.exe", nullptr}};
constexpr std::wstring_view kWorkServices[] = {L"Steam Client Service", L"XblAuthManager", L"XblGameSave", L"XboxNetApiSvc", L"EABackgroundService", L"EpicOnlineServices"};
constexpr Program kWorkPrograms[] = {{L"steam.exe", L"-silent"}, {L"steamwebhelper.exe", nullptr}, {L"epicgameslauncher.exe", L"-silent"}, {L"epicwebhelper.exe", nullptr},
    {L"battle.net.exe", L""}, {L"eadesktop.exe", L""}, {L"upc.exe", L""}, {L"galaxyclient.exe", L""}, {L"overwolf.exe", nullptr}, {L"xboxpcapp.exe", nullptr},
    {L"gamebar.exe", nullptr}, {L"gamebarftserver.exe", nullptr}};

std::size_t index(Id id) noexcept {
    return static_cast<std::size_t>(id);
}

} // namespace

std::wstring_view key(Id id) noexcept {
    return kKeys[index(id)];
}

std::optional<Id> from_key(std::wstring_view wanted) noexcept {
    for (const Id id : kAll) {
        if (key(id) == wanted) {
            return id;
        }
    }
    return std::nullopt;
}

Text title(Id id) noexcept {
    return kTitles[index(id)];
}

Text what(Id id) noexcept {
    return kWhat[index(id)];
}

std::optional<std::wstring_view> debloat_group(Id id) noexcept {
    return index(id) >= index(Id::updaters) ? std::optional(key(id)) : std::nullopt;
}

bool asks_first(Id id) noexcept {
    return id == Id::defender || id == Id::vbs || id == Id::shell || id == Id::search;
}

std::span<const std::wstring_view> profile_services(Id id) noexcept {
    return id == Id::game ? std::span<const std::wstring_view>(kGameServices) : id == Id::work ? std::span<const std::wstring_view>(kWorkServices) : std::span<const std::wstring_view>();
}

std::span<const Program> profile_programs(Id id) noexcept {
    return id == Id::game ? std::span<const Program>(kGamePrograms) : id == Id::work ? std::span<const Program>(kWorkPrograms) : std::span<const Program>();
}

const Program* profile_program(Id id, std::wstring_view exe_name) noexcept {
    const std::wstring name = lower(exe_name);
    for (const Program& program : profile_programs(id)) {
        if (program.name == name) {
            return &program;
        }
    }
    return nullptr;
}

std::wstring restart_command(std::wstring_view exe_path, std::wstring_view again) {
    std::wstring out = L"\"" + std::wstring(exe_path) + L"\"";
    if (!again.empty()) {
        out += L" " + std::wstring(again);
    }
    return out;
}

std::wstring_view command_exe(std::wstring_view command) noexcept {
    if (!command.starts_with(L'"')) {
        return {};
    }
    const auto end = command.find(L'"', 1);
    return end == std::wstring_view::npos ? std::wstring_view() : command.substr(1, end - 1);
}

std::string format_profile(const Profile& profile) {
    std::string out(kProfileHead);
    out += to_utf8(key(profile.id)) + "\n";
    for (const std::wstring& service : profile.services) {
        out += "svc " + to_utf8(service) + "\n";
    }
    for (const std::wstring& command : profile.commands) {
        out += "run " + to_utf8(command) + "\n";
    }
    return out;
}

std::optional<Profile> parse_profile(std::string_view text) {
    if (!text.starts_with(kProfileHead)) {
        return std::nullopt;
    }
    text.remove_prefix(kProfileHead.size());
    Profile out;
    bool first = true;
    while (!text.empty()) {
        const auto end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        if (first) {
            const auto id = from_key(to_wide(line));
            if (!id || profile_services(*id).empty()) {
                return std::nullopt;
            }
            out.id = *id;
            first = false;
        } else if (line.starts_with("svc ") && line.size() > 4) {
            out.services.push_back(to_wide(line.substr(4)));
        } else if (line.starts_with("run ") && line.size() > 4) {
            out.commands.push_back(to_wide(line.substr(4)));
        } else if (!line.empty()) {
            return std::nullopt;
        }
    }
    return first ? std::nullopt : std::optional(std::move(out));
}

bool is_blocker(std::wstring_view debugger) noexcept {
    return lower(debugger).ends_with(LR"(\system32\systray.exe)");
}

bool should_purge(const Memory& memory, std::int64_t seconds_since_last) noexcept {
    constexpr std::uint64_t kMb = 1024ULL * 1024;
    const std::uint64_t floor = std::max(memory.total / 20, 512 * kMb);
    return seconds_since_last >= kPurgeGapSeconds && memory.free < floor && memory.standby > 1024 * kMb;
}

std::vector<Row> rows(std::span<const State> states, const Words& words) {
    std::vector<Row> out;
    for (std::size_t i = 0; i < kAll.size() && i < states.size(); ++i) {
        const State& state = states[i];
        Row row;
        row.key = L"boost:" + std::wstring(key(kAll[i]));
        const std::wstring status = state.status == Status::on ? words.on : state.status == Status::off ? words.off : state.status == Status::busy ? words.busy : state.note;
        row.cells = {std::wstring(t(title(kAll[i]))), status, std::wstring(t(what(kAll[i])))};
        // the page keeps the order of the list whatever column is clicked first
        row.sort = {static_cast<double>(i), std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::quiet_NaN()};
        out.push_back(std::move(row));
    }
    return out;
}

} // namespace wincpp::taskmgr::boost
