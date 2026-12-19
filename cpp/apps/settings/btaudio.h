// "Connect" for a paired Bluetooth headset or speaker: asks the Bluetooth audio driver to open its connection, through
// the documented KSPROPERTY_ONESHOT_RECONNECT of each of the device's sound endpoints. Call on a thread with COM.
#pragma once
#include <cstddef>
#include <string>

namespace wincpp::settings {

/// How many of the device's sound connections were asked to open; 0 when it has none (not an audio device, or its
/// driver does not answer). `device_id` is a paired BtDevice's id.
std::size_t connect_bt_audio(const std::wstring& device_id);

} // namespace wincpp::settings
