// Wi-Fi through Windows' WLAN API: the networks every Wi-Fi adapter sees, connecting (a new network gets a profile
// built here from the typed password; Windows keeps it, as its own page does), disconnecting and forgetting.
// 802.1X networks and hidden networks are not set up here.
#pragma once
#include <optional>
#include <string>
#include <vector>

#include <windows.h>

#include "setwifi.h"

namespace wincpp::settings {

/// Whether there is a Wi-Fi adapter at all (and the WLAN service to ask).
bool wifi_present();

struct WifiList {
    std::vector<Network> networks; // tidied
    bool denied = false;           // Windows hides the list while location access is off for desktop apps
};
/// From the last scan. Empty with the radio off.
WifiList wifi_networks();

struct WifiRadio {
    bool software_on = false, hardware_on = true;
};
std::optional<WifiRadio> wifi_radio();

/// The saved profiles, in Windows' order: each a network with a name, a profile and its adapter. Unlike the networks
/// in range, these are told while location access is off.
std::vector<Network> wifi_known();

/// Asks for a fresh scan; kWifiScanDone comes when it is ready. Not for every refresh: a scan makes a connected
/// adapter leave its channel for a moment.
void wifi_scan();

/// Starts connecting to a saved profile; the outcome comes as a kWifiConnected event.
bool wifi_connect(const std::wstring& profile, const std::array<std::uint8_t, 16>& adapter);
bool wifi_disconnect();
/// Deletes a saved profile: Windows forgets the password, and a connected network drops.
bool wifi_forget(const std::wstring& profile);

enum class WifiAdd { started, bad_key, no_adapter, policy, exists, refused, not_started };
struct WifiAddResult {
    WifiAdd outcome = WifiAdd::refused;
    KeyCheck key = KeyCheck::none; // for bad_key
    std::wstring detail;           // for refused: Windows' own reason
};
/// Saves a profile for a network that has none and starts connecting. An existing profile of that name is never
/// written over. On `started` the caller forgets the profile again if the connection fails, so that a wrong
/// password is not kept.
WifiAddResult wifi_add_and_connect(const Network& network, std::wstring key);

/// Windows' own text for a WLAN reason code.
std::wstring wifi_reason(unsigned long code);

/// What a watched event is, in the message's wParam; for kWifiConnected lParam is the reason code (0: it worked).
enum WifiEvent : unsigned { kWifiChanged = 1, kWifiConnected = 2 };
/// Posts `message` to `window` on scan results, connects and disconnects, for as long as the program runs.
void wifi_watch(HWND window, UINT message);

} // namespace wincpp::settings
