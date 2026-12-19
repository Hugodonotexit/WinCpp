// The Display and Network pages without Windows: picking a screen mode, scale steps, HDR state, and what a network
// adapter's figures mean.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace wincpp::settings {

// ---- display ----

struct Mode {
    std::uint32_t width = 0, height = 0, hz = 0;
    bool operator==(const Mode&) const = default;
};

/// Every resolution among the modes, largest first, once each.
std::vector<std::pair<std::uint32_t, std::uint32_t>> resolutions(std::span<const Mode> modes);
/// The refresh rates a resolution has, lowest first, once each.
std::vector<std::uint32_t> rates_at(std::span<const Mode> modes, std::uint32_t width, std::uint32_t height);
/// The mode for another resolution: the current refresh rate when the resolution has it, else its highest.
Mode with_resolution(std::span<const Mode> modes, Mode current, std::uint32_t width, std::uint32_t height);
/// A mode after the display is turned from one orientation to another (0 landscape, 1 portrait, 2 and 3 the same
/// flipped): a quarter turn swaps width and height.
Mode turned(Mode mode, unsigned from, unsigned to) noexcept;

/// The scales Windows offers, in percent. A display's steps are counted from its recommended scale (step 0);
/// `lowest` is its smallest step, which is always 100%.
inline constexpr std::uint32_t kScales[] = {100, 125, 150, 175, 200, 225, 250, 300, 350, 400, 450, 500};
std::optional<std::uint32_t> scale_percent(int lowest, int step) noexcept;

/// From the bits Windows reports for "advanced colour": nothing when the display cannot do HDR or it is forced
/// off, else whether it is on.
std::optional<bool> hdr_state(std::uint32_t bits) noexcept;

// ---- network ----

struct Ipv4 {
    std::array<std::uint8_t, 4> address = {};
    std::uint8_t prefix = 0;
};

struct Adapter {
    std::wstring name, description;
    bool wifi = false, up = false, dhcp = false;
    std::uint64_t bits_per_second = 0, received = 0, sent = 0;
    std::vector<Ipv4> ipv4;
    std::vector<std::wstring> ipv6, gateways, dns; // as text; no link-local IPv6
    std::wstring mac;
    std::optional<bool> internet; // nothing: Windows does not say
};

/// 169.254.x.x: the adapter is up but got no address from DHCP.
bool link_local(const Ipv4& ip) noexcept;

enum class NetStatus { not_connected, internet, no_address, no_internet, connected };
NetStatus status(const Adapter& adapter) noexcept;

/// "192.168.1.5/24".
std::wstring ipv4_text(const Ipv4& ip);
/// "A4:5E:60:01:02:03"; at most eight bytes are shown.
std::wstring mac_text(std::span<const std::uint8_t> bytes);
/// The link speed as a number and whether it is in Gbps (else Mbps): "866", "2.5". Nothing below 1 Mbps.
std::optional<std::pair<std::wstring, bool>> link_speed(std::uint64_t bits_per_second, wchar_t point);
/// Several values in one row; a dash for none.
std::wstring joined(std::span<const std::wstring> values);

} // namespace wincpp::settings
