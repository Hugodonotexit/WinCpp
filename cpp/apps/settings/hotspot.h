// The mobile hotspot through Windows.Networking.NetworkOperators: on and off, the name and the password of the
// shared Wi-Fi. Every call waits for Windows: off the window's thread, after radio_thread_init().
#pragma once
#include <optional>
#include <string>

namespace wincpp::settings {

struct Hotspot {
    std::optional<bool> on; // nothing: no internet connection to share, or no Wi-Fi card that can host one
    std::wstring name, password;
    std::wstring note; // why the last change failed, in Windows' words; empty when it did not
    bool failed = false; // the last change failed (the note may still be empty)
};

Hotspot read_hotspot();
Hotspot switch_hotspot(bool on);
/// A new name or a new password; Windows uses them the next time the hotspot starts.
Hotspot configure_hotspot(const std::optional<std::wstring>& name, const std::optional<std::wstring>& password);

} // namespace wincpp::settings
