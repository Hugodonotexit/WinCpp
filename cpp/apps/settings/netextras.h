// The parts of the Network and Display pages that Windows keeps elsewhere: the proxy every browser reads, the VPN
// profiles, and a night light of our own. Documented Windows calls only; nothing here runs a command.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace wincpp::settings {

// ---- proxy (the user's WinINet settings) ----
struct Proxy {
    bool on = false;
    std::wstring address, script;
};
Proxy proxy();
/// Each saves one value and tells the running programs to read the settings again. A Windows error code; 0 = done.
unsigned long set_proxy_on(bool on);
unsigned long set_proxy_address(std::wstring_view address); // a new address also switches the proxy on
unsigned long set_proxy_script(std::wstring_view address);

// ---- VPN ----
struct Vpn {
    std::wstring name;
    std::wstring book; // the phone book file that holds it; empty: the one of all users
    bool on = false;
};
/// The profiles of this PC, those of all users and the user's own, and whether each is connected.
std::vector<Vpn> vpns();
struct Dialled {
    unsigned long code = 0;   // 0: connected
    bool no_password = false; // Windows has no password saved for the profile
    std::wstring message;     // Windows' words for the error
};
/// Connects with the name and password Windows saved for the profile. Waits until it is up or failed: off the
/// window's thread.
Dialled vpn_dial(const Vpn& vpn);
bool vpn_hang_up(std::wstring_view name);

// ---- night light ----
// Windows' own night light is an undocumented blob that differs by build, so this is a filter of our own: warmer
// colours on every display, kept up by a small copy of this program ("--nightlight") while it is on.

/// The strength in the settings file: one of kNightSteps.
std::uint32_t night_kelvin();
/// Saves it. While it is on the helper runs, and starts at sign-in (a value under the user's Run key, removed
/// again when the light is switched off); switched off, the helper puts the colours back and ends.
void set_night(std::uint32_t kelvin);
/// The helper: returns when the light is off. A second copy returns at once.
int night_helper();

} // namespace wincpp::settings
