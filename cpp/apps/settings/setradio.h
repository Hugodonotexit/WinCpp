// The Bluetooth page without Windows: the device list as shown, airplane mode from the radios' states, and what a
// pairing result means.
#pragma once
#include <optional>
#include <string>
#include <string_view>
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

/// The device's Bluetooth address as twelve upper-case hex digits, from a paired device's id
/// ("Bluetooth#Bluetooth00:1a:7d:da:71:13-a1:b2:c3:d4:e5:f6" gives "A1B2C3D4E5F6"); empty when the id has none.
std::wstring bt_address(std::wstring_view device_id);
/// Whether a sound driver's device path belongs to the Bluetooth device of that address: the path names it
/// between separators ("...&0&A1B2C3D4E5F6_C00000000#...").
bool path_has_address(std::wstring_view path, std::wstring_view address);

enum class PairOutcome { paired, already_paired, refused, needs_typed_pin, cancelled, failed };
/// From Windows' DevicePairingResultStatus number (radios.cpp checks the numbers used against the SDK's).
PairOutcome pair_outcome(int status) noexcept;

} // namespace wincpp::settings
