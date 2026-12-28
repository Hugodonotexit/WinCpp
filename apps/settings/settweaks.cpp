#include "settweaks.h"

#include <algorithm>

#include "setregion.h" // is_guid

namespace wincpp::settings {

namespace {

constexpr std::pair<Machine, std::wstring_view> kJobs[] = {{Machine::fast_startup, L"fast-startup"}, {Machine::graphics_queue, L"graphics-queue"}, {Machine::newest_updates, L"newest-updates"},
    {Machine::pause_updates, L"pause-updates"}, {Machine::active_hours, L"active-hours"}, {Machine::name_servers, L"name-servers"}, {Machine::private_network, L"private-network"}, {Machine::pc_name, L"pc-name"}, {Machine::recovery_menu, L"recovery-menu"},
    {Machine::update_wincpp, L"update-wincpp"}};

constexpr NameServers kServers[] = {{L"", L"", L""}, {L"Cloudflare", L"1.1.1.1,1.0.0.1", L"2606:4700:4700::1111,2606:4700:4700::1001"}, {L"Google", L"8.8.8.8,8.8.4.4", L"2001:4860:4860::8888,2001:4860:4860::8844"},
    {L"Quad9", L"9.9.9.9,149.112.112.112", L"2620:fe::fe,2620:fe::9"}, {L"AdGuard", L"94.140.14.14,94.140.15.15", L"2a10:50c0::ad1:ff,2a10:50c0::ad2:ff"}};

bool is_digit(wchar_t c) noexcept {
    return c >= L'0' && c <= L'9';
}

/// A whole path on a drive, with nothing in it that a command line or a path reads in another way.
bool is_local_folder(std::wstring_view path) noexcept {
    const bool on_drive = path.size() > 3 && path.size() < 260 && ((path[0] >= L'A' && path[0] <= L'Z') || (path[0] >= L'a' && path[0] <= L'z')) && path.substr(1, 2) == L":\\";
    return on_drive && path.back() != L' ' && path.find(L"..") == std::wstring_view::npos && std::none_of(path.begin() + 2, path.end(), [](wchar_t c) { return c < L' ' || std::wstring_view(L"\"/:*?<>|").find(c) != std::wstring_view::npos; });
}

bool valid(const MachineJob& job) {
    const bool no_target = job.target.empty();
    switch (job.what) {
    case Machine::fast_startup:
    case Machine::graphics_queue:
    case Machine::newest_updates: return no_target && (job.number == 0 || job.number == 1);
    case Machine::pause_updates: return no_target && job.number >= 0 && job.number <= kLongestPause;
    case Machine::active_hours: return no_target && job.number >= 0 && valid_active_hours(job.number / 100, job.number % 100);
    case Machine::name_servers: return job.number >= 0 && job.number < static_cast<int>(std::size(kServers)) && is_guid(job.target);
    case Machine::private_network: return (job.number == 0 || job.number == 1) && is_guid(job.target);
    case Machine::pc_name: return job.number == 0 && valid_pc_name(job.target);
    case Machine::recovery_menu: return no_target && job.number == 0;
    case Machine::update_wincpp: return job.number == 0 && is_local_folder(job.target);
    }
    return false;
}

/// Calls `each` with the start and the length of every part of the list, its ';' not counted.
template <class Each> void parts(std::wstring_view list, const Each& each) {
    for (std::size_t at = 0; at < list.size();) {
        const std::size_t end = std::min(list.find(L';', at), list.size());
        if (end > at) {
            each(list.substr(at, end - at));
        }
        at = end + 1;
    }
}

bool is_part(std::wstring_view part, std::wstring_view name) noexcept {
    return part.size() > name.size() && part.starts_with(name) && part[name.size()] == L'=';
}

} // namespace

std::optional<std::wstring> part_of(std::wstring_view list, std::wstring_view name) {
    std::optional<std::wstring> out;
    parts(list, [&](std::wstring_view part) {
        if (!out && is_part(part, name)) {
            out = std::wstring(part.substr(name.size() + 1));
        }
    });
    return out;
}

std::wstring with_part(std::wstring_view list, std::wstring_view name, std::wstring_view value) {
    std::wstring out;
    bool written = value.empty();
    const auto add = [&out](std::wstring_view part) { out.append(part).push_back(L';'); };
    const std::wstring ours = std::wstring(name) + L"=" + std::wstring(value);
    parts(list, [&](std::wstring_view part) {
        if (!is_part(part, name)) {
            add(part);
        } else if (!written) {
            add(ours);
            written = true;
        }
    });
    if (!written) {
        add(ours);
    }
    return out;
}

std::array<std::uint8_t, 32> accent_tones(std::uint8_t red, std::uint8_t green, std::uint8_t blue) noexcept {
    // how far each tone goes towards white (above 0) or black (below 0), measured on the tones Windows makes of its own blue
    constexpr float kTowards[] = {0.65F, 0.46F, 0.26F, 0.0F, -0.26F, -0.45F, -0.69F};
    const std::uint8_t colour[3] = {red, green, blue};
    std::array<std::uint8_t, 32> out{};
    for (std::size_t tone = 0; tone < std::size(kTowards); ++tone) {
        const float by = kTowards[tone];
        for (std::size_t i = 0; i < 3; ++i) {
            const auto c = static_cast<float>(colour[i]);
            out[tone * 4 + i] = static_cast<std::uint8_t>((by >= 0 ? c + (255.0F - c) * by : c * (1.0F + by)) + 0.5F);
        }
    }
    for (std::size_t i = 0; i < 3; ++i) {
        out[28 + i] = static_cast<std::uint8_t>(255 - colour[i]);
    }
    return out;
}

std::wstring name_of_use(std::wstring_view key) {
    if (const std::size_t folder = key.rfind(L'#'); folder != std::wstring_view::npos) {
        return std::wstring(key.substr(folder + 1));
    }
    key = key.substr(0, key.rfind(L'_')); // the publisher's hash
    if (const std::size_t dot = key.rfind(L'.'); dot != std::wstring_view::npos && dot + 1 < key.size()) {
        key.remove_prefix(dot + 1);
    }
    return std::wstring(key);
}

Span span_of(std::uint64_t seconds) noexcept {
    return {seconds / 86400, static_cast<unsigned>(seconds / 3600 % 24), static_cast<unsigned>(seconds / 60 % 60)};
}

std::span<const NameServers> name_servers() noexcept {
    return kServers;
}

std::optional<std::size_t> name_servers_index(std::wstring_view ipv4) noexcept {
    for (std::size_t i = 0; i < std::size(kServers); ++i) {
        // Windows writes the list with commas or with spaces
        const std::wstring_view known = kServers[i].ipv4;
        if (known.size() == ipv4.size() && std::equal(known.begin(), known.end(), ipv4.begin(), [](wchar_t a, wchar_t b) { return a == b || (a == L',' && b == L' '); })) {
            return i;
        }
    }
    return std::nullopt;
}

bool valid_pc_name(std::wstring_view name) noexcept {
    const auto allowed = [](wchar_t c) { return is_digit(c) || (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || c == L'-'; };
    return !name.empty() && name.size() <= 15 && name.front() != L'-' && name.back() != L'-' && std::all_of(name.begin(), name.end(), allowed) && !std::all_of(name.begin(), name.end(), is_digit);
}

bool valid_active_hours(int start, int end) noexcept {
    if (start < 0 || start > 23 || end < 0 || end > 23) {
        return false;
    }
    const int hours = (end - start + 24) % 24;
    return hours >= 1 && hours <= 18;
}

std::optional<std::wstring> machine_arguments(const MachineJob& job) {
    if (!valid(job)) {
        return std::nullopt;
    }
    for (const auto& [known, name] : kJobs) {
        if (known == job.what) {
            return L"--machine " + std::wstring(name) + L" " + std::to_wstring(job.number) + (job.target.empty() ? L"" : L" " + job.target);
        }
    }
    return std::nullopt;
}

std::optional<MachineJob> machine_job_from(std::wstring_view arguments) {
    constexpr std::wstring_view kOption = L"--machine ";
    if (!arguments.starts_with(kOption)) {
        return std::nullopt;
    }
    arguments.remove_prefix(kOption.size());
    const auto word = [&arguments] {
        const std::size_t end = std::min(arguments.find(L' '), arguments.size());
        const std::wstring_view out = arguments.substr(0, end);
        arguments.remove_prefix(std::min(end + 1, arguments.size()));
        return out;
    };
    const std::wstring_view name = word(), number = word();
    if (number.empty() || number.size() > 4 || !std::all_of(number.begin(), number.end(), is_digit)) {
        return std::nullopt;
    }
    MachineJob job;
    for (const wchar_t c : number) {
        job.number = job.number * 10 + (c - L'0');
    }
    job.target = std::wstring(arguments); // the rest: valid() takes spaces only in a path
    for (const auto& [known, called] : kJobs) {
        if (called == name) {
            job.what = known;
            return valid(job) ? std::optional(std::move(job)) : std::nullopt;
        }
    }
    return std::nullopt;
}

} // namespace wincpp::settings
