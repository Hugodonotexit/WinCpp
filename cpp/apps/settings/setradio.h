// The Bluetooth page without Windows: the device list as shown, airplane mode from the radios' states, and what a
// pairing result means.
#pragma once
#include <optional>
#include <string>
#include <vector>

namespace wincpp::settings {

struct BtDevice {
    std::wstring id, name;
    bool connected = false;
    bool operator==(const BtDevice&) const = default;
};
/// Connected ones first, then by name without regard to case; devices without a name are dropped.
std::vector<BtDevice> sorted_devices(std::vector<BtDevice> devices);

/// Airplane mode is "every radio is off"; nothing on a PC without radios.
std::optional<bool> airplane_of(const std::vector<bool>& radios_on) noexcept;

enum class PairOutcome { paired, already_paired, refused, needs_typed_pin, cancelled, failed };
/// From Windows' DevicePairingResultStatus number (radios.cpp checks the numbers used against the SDK's).
PairOutcome pair_outcome(int status) noexcept;

} // namespace wincpp::settings
