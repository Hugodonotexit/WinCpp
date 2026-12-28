// What the pages for Windows' smaller settings need without Windows: lists kept in one registry text, the tones of
// an accent colour, names out of Windows' permission records, and the jobs that ask for administrator rights.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace wincpp::settings {

// ---- "Name=value;Name=value;", as DirectX keeps its settings ----

std::optional<std::wstring> part_of(std::wstring_view list, std::wstring_view name);
/// The list with that part set, the others as they are; an empty value takes the part out.
std::wstring with_part(std::wstring_view list, std::wstring_view name, std::wstring_view value);

// ---- the accent colour ----

/// Windows keeps an accent as eight tones: three lighter ones, the colour itself, three darker ones and a contrast,
/// four bytes each (red, green, blue, 0). `red`, `green` and `blue` are the colour itself.
std::array<std::uint8_t, 32> accent_tones(std::uint8_t red, std::uint8_t green, std::uint8_t blue) noexcept;

// ---- who used the camera last ----

/// A program's short name from the key Windows records its use under: "C:#Tools#cam.exe" is "cam.exe", a Store
/// app's "Microsoft.WindowsCamera_8wekyb3d8bbwe" is "WindowsCamera".
std::wstring name_of_use(std::wstring_view key);

// ---- a time span ----

struct Span {
    std::uint64_t days = 0;
    unsigned hours = 0, minutes = 0;
    bool operator==(const Span&) const = default;
};
Span span_of(std::uint64_t seconds) noexcept;

// ---- name servers ----

/// Name servers known by name; the first entry has none: those the network hands out.
struct NameServers {
    const wchar_t *name, *ipv4, *ipv6;
};
std::span<const NameServers> name_servers() noexcept;
/// Which of them an adapter's own list of IPv4 servers is; nothing for others.
std::optional<std::size_t> name_servers_index(std::wstring_view ipv4) noexcept;

// ---- jobs with administrator rights ----

/// What `wincpp-settings --machine <job> <number> [target]` does. The number is 0 or 1 for a switch, days for a pause
/// (0 ends it), start * 100 + end for the active hours, an index of name_servers(), 1 for a private network.
/// The target of update_wincpp is the folder the update was downloaded into.
enum class Machine { fast_startup, graphics_queue, newest_updates, pause_updates, active_hours, name_servers, private_network, pc_name, recovery_menu, update_wincpp };
struct MachineJob {
    Machine what = Machine::fast_startup;
    int number = 0;
    std::wstring target{}; // an adapter's or a network's id, or the new name
    bool operator==(const MachineJob&) const = default;
};
inline constexpr int kLongestPause = 35; // days, as Windows itself allows
/// The command line for it. Nothing when the job is not one the other side would take.
std::optional<std::wstring> machine_arguments(const MachineJob& job);
/// The job of such a command line, checked: nothing for any other text.
std::optional<MachineJob> machine_job_from(std::wstring_view arguments);

/// A PC's name: 1 to 15 letters, digits and hyphens, no hyphen at either end, and not digits alone.
bool valid_pc_name(std::wstring_view name) noexcept;
/// Windows' limit: the active hours last 1 to 18 hours, also over midnight.
bool valid_active_hours(int start, int end) noexcept;

} // namespace wincpp::settings
