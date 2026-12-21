// wincpp-debloat                 show what would be changed (nothing is modified)
// wincpp-debloat --apply         change it (administrator)
// wincpp-debloat --undo          put everything back
// wincpp-debloat --status <g>    whether group <g> is applied: prints on/off, exit code 0 = applied
// Group flags (--updaters --defender --ntfs --dns --background --vbs --search) select those groups in place of the base one.
//
// Every change goes through a journal of its group (%ProgramFiles%\WinCpp\journal\tweaks-<group>.journal): the old
// state is written down before the change, --undo plays it back, and so does uninstalling the debloat component.
// A group counts as applied while its journal exists.
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include <windows.h>

#include <wincpp/config.h>
#include <wincpp/defender.h>
#include <wincpp/files.h>
#include <wincpp/journal.h>
#include <wincpp/processes.h>
#include <wincpp/registry.h>
#include <wincpp/services.h>
#include <wincpp/tasks.h>
#include <wincpp/text.h>
#include <wincpp/textblock.h>
#include <wincpp/utf16.h>

#include "rules.h"

using namespace wincpp;
using debloat::Group;

namespace {

constexpr std::wstring_view kGroupFlags[] = {L"base", L"updaters", L"defender", L"ntfs", L"dns", L"background", L"vbs", L"search"};

std::wstring_view name_of(Group group) noexcept {
    return kGroupFlags[static_cast<std::size_t>(group)];
}

std::filesystem::path journal_path(Group group) {
    return install_root() / L"journal" / debloat::journal_name(group);
}

void line(std::wstring_view text) {
    write_out(std::wstring(text) + L"\n");
}

/// One change: what the plan prints for it, and how it is made through the journal.
struct Step {
    std::wstring label;
    std::function<Result<void>(journal::Journal&)> run;
};

struct Plan {
    std::vector<Step> steps;
    std::vector<std::wstring> notes; // what was left alone and why
};

std::wstring env(const wchar_t* name) {
    wchar_t buffer[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(name, buffer, MAX_PATH);
    return n > 0 && n < MAX_PATH ? std::wstring(buffer, n) : std::wstring();
}

std::filesystem::path system_dir() {
    wchar_t buffer[MAX_PATH] = {};
    const UINT n = GetSystemDirectoryW(buffer, MAX_PATH);
    return std::filesystem::path(std::wstring(buffer, n < MAX_PATH ? n : 0));
}

/// Tells the DNS client to forget what it resolved, so that a changed hosts file counts at once.
void flush_dns() {
    using Flush = BOOL(WINAPI*)();
    if (const HMODULE dll = LoadLibraryExW(L"dnsapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        if (const auto flush = reinterpret_cast<Flush>(reinterpret_cast<void*>(GetProcAddress(dll, "DnsFlushResolverCache")))) {
            (void)flush();
        }
        FreeLibrary(dll);
    }
}

void add_services(Group group, Plan& plan) {
    for (const debloat::ServiceItem& item : debloat::services(group)) {
        const auto mode = service_start_mode(item.name);
        if (!mode || !mode.value() || *mode.value() == StartMode::disabled) {
            continue; // not on this Windows, or already off
        }
        const std::wstring name(item.name);
        plan.steps.push_back({tf<Text::debloat_step_service>(name, t(item.why)), [name](journal::Journal& journal) -> Result<void> {
            if (const auto r = journal.set_service(name, StartMode::disabled); !r) {
                return r;
            }
            stop_service(name);
            return {};
        }});
    }
}

/// A per-user key of the user at the desktop. After an elevation with another account's password HKCU is that
/// administrator's, and the tweaks would land in an account nobody looks at.
std::wstring for_desktop_user(std::wstring_view key) {
    static const std::wstring sid = desktop_user_sid();
    return user_key(key, sid);
}

void add_registry(Group group, Plan& plan) {
    for (const debloat::RegItem& item : debloat::registry(group)) {
        const std::wstring key = for_desktop_user(item.key), value(item.value);
        const auto now = reg_read(key, value);
        if (now && now.value()) {
            const auto number = reg_as_dword(*now.value());
            if (!number) {
                plan.notes.push_back(tf<Text::debloat_not_dword>(key, value));
                continue;
            }
            if (*number == item.data) {
                continue;
            }
        }
        const std::uint32_t data = item.data;
        plan.steps.push_back({tf<Text::debloat_step_reg>(key, value, data, t(item.why)), [key, value, data](journal::Journal& journal) {
            return journal.set_reg(key, value, reg_dword(data));
        }});
    }
}

void add_updaters(Plan& plan) {
    const auto all = tasks::list();
    if (!all) {
        plan.notes.push_back(all.error().message);
    } else {
        for (const std::wstring& path : all.value()) {
            if (!debloat::is_updater_task(path)) {
                continue;
            }
            const auto on = tasks::enabled(path);
            if (on && on.value() && *on.value()) {
                plan.steps.push_back({tf<Text::debloat_step_task>(path), [path](journal::Journal& journal) {
                    return journal.set_task_enabled(path, false);
                }});
            }
        }
    }
    const auto ours = tasks::enabled(debloat::kWingetTask);
    if (ours && ours.value()) {
        return; // the weekly task is there
    }
    wchar_t found[MAX_PATH] = {};
    if (SearchPathW(nullptr, L"winget.exe", nullptr, MAX_PATH, found, nullptr) == 0) {
        plan.notes.emplace_back(t(Text::debloat_no_winget));
        return;
    }
    // conhost --headless: no console window flashes up on the user's screen every Sunday
    tasks::Weekly task{std::wstring(debloat::kWingetTask), (system_dir() / L"conhost.exe").native(),
        L"--headless cmd.exe /c winget upgrade --all --silent --accept-source-agreements --accept-package-agreements --disable-interactivity", 12};
    plan.steps.push_back({tf<Text::debloat_step_winget>(task.path), [task](journal::Journal& journal) {
        return journal.add_weekly_task(task);
    }});
}

/// Folders of build tools and game libraries that exist on this PC: many small files read over and over.
std::vector<std::wstring> defender_paths() {
    std::vector<std::wstring> wanted;
    const std::wstring home = env(L"USERPROFILE"), local = env(L"LOCALAPPDATA"), programs = env(L"ProgramFiles");
    if (!home.empty()) {
        for (const wchar_t* sub : {L".cargo", L".rustup", LR"(.nuget\packages)", LR"(.gradle\caches)", LR"(.m2\repository)"}) {
            wanted.push_back(home + L"\\" + sub);
        }
    }
    if (!local.empty()) {
        for (const wchar_t* sub : {L"npm-cache", LR"(pip\cache)", LR"(Yarn\Cache)", LR"(pnpm\store)"}) {
            wanted.push_back(local + L"\\" + sub);
        }
    }
    if (!programs.empty()) {
        wanted.push_back(programs + LR"(\Epic Games)");
    }
    const auto steam = reg_read(for_desktop_user(LR"(HKCU\Software\Valve\Steam)"), L"SteamPath");
    if (steam && steam.value()) {
        if (auto root = reg_as_string(*steam.value()); root && !root->empty()) {
            wanted.push_back(*root + LR"(\steamapps\common)");
            const auto vdf = read_file(std::filesystem::path(*root) / L"steamapps" / L"libraryfolders.vdf");
            if (vdf && vdf.value()) {
                for (const std::wstring& library : debloat::parse_vdf_paths(*vdf.value())) {
                    wanted.push_back(library + LR"(\steamapps\common)");
                }
            }
        }
    }
    std::vector<std::wstring> out;
    for (std::wstring& path : wanted) {
        for (wchar_t& c : path) {
            if (c == L'/') {
                c = L'\\';
            }
        }
        std::error_code ec;
        if (std::filesystem::is_directory(path, ec) && !defender::contains(out, path)) {
            out.push_back(std::move(path));
        }
    }
    return out;
}

void add_defender(Plan& plan) {
    const auto now = defender::exclusions();
    if (!now) {
        plan.notes.push_back(now.error().message);
        return;
    }
    if (!now.value().visible) {
        plan.notes.emplace_back(t(Text::debloat_defender_hidden));
    }
    const auto add = [&](defender::Kind kind, const std::wstring& value, const std::vector<std::wstring>& have) {
        if (defender::contains(have, value)) {
            return;
        }
        plan.steps.push_back({tf<Text::debloat_step_exclusion>(value), [kind, value](journal::Journal& journal) {
            return journal.add_defender_exclusion(kind, value);
        }});
    };
    for (const std::wstring& path : defender_paths()) {
        add(defender::Kind::path, path, now.value().paths);
    }
    for (const std::wstring_view process : debloat::defender_processes()) {
        add(defender::Kind::process, std::wstring(process), now.value().processes);
    }
}

void add_dns(Plan& plan) {
    const std::filesystem::path hosts = system_dir() / L"drivers" / L"etc" / L"hosts";
    const auto text = read_file(hosts);
    if (!text) {
        plan.notes.push_back(text.error().message);
        return;
    }
    if (text.value() && has_block(*text.value(), debloat::kHostsBegin)) {
        return;
    }
    plan.steps.push_back({tf<Text::debloat_step_hosts>(debloat::hosts_count(), hosts.native()), [hosts](journal::Journal& journal) -> Result<void> {
        if (const auto r = journal.add_text_block(hosts, debloat::kHostsBegin, debloat::hosts_body(), debloat::kHostsEnd); !r) {
            return r;
        }
        flush_dns();
        return {};
    }});
}

Plan plan_of(Group group) {
    Plan plan;
    add_services(group, plan);
    add_registry(group, plan);
    switch (group) {
    case Group::updaters: add_updaters(plan); break;
    case Group::defender: add_defender(plan); break;
    case Group::dns: add_dns(plan); break;
    default: break;
    }
    return plan;
}

void show(const std::vector<Group>& groups) {
    line(t(Text::debloat_dry_run));
    for (const Group group : groups) {
        line(L"");
        line(tf<Text::debloat_group>(name_of(group)));
        const Plan plan = plan_of(group);
        for (const Step& step : plan.steps) {
            line(L"  " + step.label);
        }
        for (const std::wstring& note : plan.notes) {
            line(L"  " + note);
        }
        if (plan.steps.empty() && plan.notes.empty()) {
            line(L"  " + std::wstring(t(Text::debloat_nothing)));
        }
    }
}

int apply(const std::vector<Group>& groups) {
    std::size_t done = 0, failed = 0;
    bool restart = false;
    for (const Group group : groups) {
        line(tf<Text::debloat_group>(name_of(group)));
        const Plan plan = plan_of(group);
        for (const std::wstring& note : plan.notes) {
            line(L"  " + note);
        }
        if (plan.steps.empty()) {
            line(L"  " + std::wstring(t(Text::debloat_nothing)));
            continue;
        }
        auto journal = journal::Journal::open(journal_path(group));
        if (!journal) {
            write_err(journal.error().message + L"\n");
            return 1;
        }
        for (const Step& step : plan.steps) {
            if (const auto r = step.run(journal.value())) {
                line(L"  " + tf<Text::debloat_done>(step.label));
                ++done;
            } else {
                line(L"  " + tf<Text::debloat_failed>(step.label, r.error().message));
                ++failed;
            }
        }
        journal.value().discard_if_empty(); // every step failed before its record: the group is not applied
        restart = restart || group == Group::ntfs || group == Group::vbs || group == Group::background;
    }
    line(tf<Text::debloat_applied>(done, failed));
    if (restart && done > 0) {
        line(t(Text::debloat_restart));
    }
    return failed == 0 ? 0 : 1;
}

int undo(const std::vector<Group>& groups) {
    int code = 0;
    for (const Group group : groups) {
        const std::filesystem::path file = journal_path(group);
        std::error_code ec;
        if (!std::filesystem::exists(file, ec)) {
            line(tf<Text::debloat_nothing_to_undo>(name_of(group)));
            continue;
        }
        auto journal = journal::Journal::open(file);
        const auto r = journal ? journal.value().undo() : Result<void>(journal.error());
        if (r) {
            line(tf<Text::debloat_undone>(name_of(group)));
            if (group == Group::dns) {
                flush_dns();
            }
        } else {
            write_err(tf<Text::debloat_undo_failed>(name_of(group), r.error().message) + L"\n");
            code = 1;
        }
    }
    return code;
}

std::optional<Group> group_of(std::wstring_view name) noexcept {
    return name == L"base" ? std::optional(Group::base) : debloat::parse_group(name);
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    apply_configured_language();
    enum class Mode { show, apply, undo } mode = Mode::show;
    std::vector<Group> groups;
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view arg = argv[i];
        if (arg == L"--apply") {
            mode = Mode::apply;
        } else if (arg == L"--undo") {
            mode = Mode::undo;
        } else if (arg == L"--help" || arg == L"-h" || arg == L"/?") {
            line(t(Text::debloat_usage));
            return 0;
        } else if (arg == L"--status") {
            const auto group = i + 1 < argc ? group_of(argv[i + 1]) : std::nullopt;
            if (!group) {
                write_err(tf<Text::debloat_unknown>(i + 1 < argc ? std::wstring_view(argv[i + 1]) : arg) + L"\n");
                return 2;
            }
            std::error_code ec;
            const bool on = std::filesystem::exists(journal_path(*group), ec);
            line(t(on ? Text::debloat_status_on : Text::debloat_status_off));
            return on ? 0 : 1;
        } else if (const auto group = arg.starts_with(L"--") ? debloat::parse_group(arg.substr(2)) : std::nullopt) {
            groups.push_back(*group);
        } else {
            write_err(tf<Text::debloat_unknown>(arg) + L"\n" + std::wstring(t(Text::debloat_usage)) + L"\n");
            return 2;
        }
    }
    if (groups.empty()) {
        groups.push_back(Group::base);
    }
    if (mode == Mode::show) {
        show(groups);
        return 0;
    }
    if (!is_elevated()) {
        write_err(std::wstring(t(Text::debloat_need_admin)) + L"\n");
        return 3;
    }
    return mode == Mode::apply ? apply(groups) : undo(groups);
}
