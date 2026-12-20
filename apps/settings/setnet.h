// What the proxy, hotspot and night-light rows need without Windows: which texts are acceptable, and the colours
// of a warmer screen.
#pragma once
#include <array>
#include <cstdint>
#include <string_view>

namespace wincpp::settings {

/// A proxy address as Windows takes it: "host:port" or "http=h:p;https=h:p". Empty clears it.
bool valid_proxy(std::wstring_view text) noexcept;
/// The address of a setup script: an http, https or file address. Empty clears it.
bool valid_proxy_script(std::wstring_view text) noexcept;

/// A hotspot's network name: 1 to 32 bytes as UTF-8, not blank.
bool valid_hotspot_name(std::wstring_view text) noexcept;
/// Its password (WPA2): 8 to 63 printable ASCII characters.
bool valid_hotspot_password(std::wstring_view text) noexcept;

/// The night light's strengths on offer, as colour temperatures in Kelvin; 0 is off.
inline constexpr std::uint32_t kNightSteps[] = {0, 5500, 4800, 4200, 3600};
/// The value of the settings file as one of the steps; anything else is off.
std::uint32_t night_step(std::string_view stored) noexcept;
/// How much of red, green and blue a colour temperature leaves, 0..1, against a 6500 K screen (Tanner Helland's
/// approximation).
std::array<float, 3> night_gains(std::uint32_t kelvin) noexcept;
/// What a display is told for it: for each of red, green and blue, the output for each of 256 inputs. 0 Kelvin is
/// the plain ramp.
using Ramp = std::array<std::array<std::uint16_t, 256>, 3>;
Ramp night_ramp(std::uint32_t kelvin) noexcept;

} // namespace wincpp::settings
