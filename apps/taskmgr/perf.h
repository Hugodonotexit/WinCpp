// The parts of the Performance page that need no Windows call: the history behind a graph, reading the names
// Windows gives its counters, and the texts and the scale of a graph.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace wincpp::taskmgr {

/// One graph shows a minute, a value per second.
inline constexpr std::size_t kHistory = 60;

/// The last kHistory values of one measure.
class History {
public:
    void push(float value) noexcept;
    /// Oldest first; shorter than kHistory until a minute has passed.
    std::vector<float> values() const;
    std::size_t size() const noexcept { return count_; }
    float last() const noexcept;
    float max() const noexcept;

private:
    std::array<float, kHistory> ring_ = {};
    std::size_t next_ = 0, count_ = 0;
};

// ---- counter instance names ----

/// "0 C:" or "1 D: E:" (PhysicalDisk) -> the disk's number and its letters. Nothing for "_Total".
struct DiskName {
    unsigned number = 0;
    std::wstring letters;
    bool operator==(const DiskName&) const = default;
};
std::optional<DiskName> parse_disk(std::wstring_view instance);

/// "pid_4_luid_0x0_0xE4F8_phys_0_eng_0_engtype_3D" (GPU Engine) -> "3D"; empty when the name has no type.
std::wstring_view engine_type(std::wstring_view instance) noexcept;
/// "..._luid_0x00000000_0x0000E4F8_phys_0..." (GPU Engine, GPU Adapter Memory) -> 0xE4F8: the graphics card the
/// line is about, its high part first. Nothing when the name has none.
std::optional<std::uint64_t> card_of(std::wstring_view instance) noexcept;
/// The load of the graphics card as Windows' Task Manager shows it: the engines of one type add up, and the
/// busiest type counts. 0..100.
float gpu_load(std::span<const std::pair<std::wstring, double>> engines);

/// The same per process ("pid_4_..." names): each process's busiest engine type.
std::unordered_map<std::uint32_t, float> gpu_by_process(std::span<const std::pair<std::wstring, double>> engines);

/// One event of the provider Microsoft-Windows-Kernel-Network: data sent or received over TCP or UDP, IPv4 or
/// IPv6. Its data starts with the process id and the number of bytes. Nothing for other events and short data.
struct NetEvent {
    std::uint32_t pid = 0;
    std::uint32_t bytes = 0;
    bool received = false;
    bool operator==(const NetEvent&) const = default;
};
std::optional<NetEvent> net_event(unsigned id, std::span<const std::uint8_t> data) noexcept;

/// Loopback and tunnel adapters, which are not network cards.
bool is_virtual_adapter(std::wstring_view name);

// ---- graph ----

/// The top of a graph whose values have no natural limit (bytes per second): the smallest of 1, 2, 5 x 10^n that
/// holds `peak`, and never below `least`.
double graph_top(double peak, double least) noexcept;

struct Point {
    int x = 0, y = 0;
    bool operator==(const Point&) const = default;
};
/// The line of a graph `width` x `height` pixels: the newest value at the right edge, a second per step, values
/// above `top` cut off. Fewer than two values give no line.
std::vector<Point> graph_points(std::span<const float> values, int width, int height, double top);

// ---- texts ----

/// "3:07:15:42" (days, hours, minutes, seconds); the days are left out on the first day.
std::wstring format_uptime(std::uint64_t seconds);
/// A link speed in bits per second: "100 Mbit/s", "2.5 Gbit/s".
std::wstring format_link(double bits_per_second, wchar_t point);
/// "4.20 GHz" from megahertz.
std::wstring format_ghz(double mhz, wchar_t point);
/// "1.4 ms".
std::wstring format_ms(double milliseconds, wchar_t point);
/// "15.9 GB" for sizes of memory; below a gigabyte "512 MB".
std::wstring format_gb(std::uint64_t bytes, wchar_t point);

} // namespace wincpp::taskmgr
