// The radio switches (Bluetooth, Wi-Fi, airplane mode) and Bluetooth devices, through Windows' WinRT interfaces
// (Windows.Devices.Radios, Windows.Devices.Enumeration); no administrator rights are needed. Every call waits for
// Windows and must run on a worker thread that called radio_thread_init().
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "setradio.h"

namespace wincpp::settings {

/// Once per worker thread, before any other call here.
void radio_thread_init();

struct Radios {
    std::optional<bool> bluetooth, wifi; // on or off; nothing without such a radio
    std::optional<bool> airplane;        // every radio is off; nothing without radios
    std::vector<BtDevice> paired;        // only while Bluetooth is on
};
Radios read_radios();

enum class RadioKind { bluetooth, wifi };
void set_radio(RadioKind kind, bool on);
/// On: every radio off. Off: Wi-Fi and Bluetooth on again (the radios that have a switch of their own).
void set_airplane(bool on);

/// Devices in range that are not paired; takes about ten seconds.
std::vector<BtDevice> nearby_devices();

struct PairResult {
    PairOutcome outcome = PairOutcome::failed;
    int code = 0;       // Windows' status number, for `failed`
    std::wstring error; // Windows' own text when the call itself failed
};
/// Pairs a device from nearby_devices(). A PIN the device shows is confirmed by the user in a box owned by
/// `owner_window`; with "no" the pairing is refused. `ask_pin_matches` and `show_pin` are the texts of the two
/// boxes, with {0} for the PIN.
PairResult pair_device(const std::wstring& id, void* owner_window, const std::wstring& ask_pin_matches, const std::wstring& show_pin);

struct UnpairResult {
    bool removed = false;
    std::wstring error;
};
UnpairResult unpair_device(const std::wstring& id);

} // namespace wincpp::settings
