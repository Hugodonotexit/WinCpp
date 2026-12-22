// The speakers and the microphone Windows uses by default: their name, volume and mute, through Core Audio.
// COM must be started on the calling thread.
#pragma once
#include <optional>
#include <string>
#include <vector>

namespace wincpp::settings {

struct Endpoint {
    std::wstring name;
    float volume = 0; // 0..1
    bool muted = false;
};

/// The default playback device, or with `microphone` the default recording device; nothing when there is none.
std::optional<Endpoint> endpoint(bool microphone);
/// False when there is no such device or it refused.
bool set_volume(bool microphone, float volume);
bool set_muted(bool microphone, bool muted);

struct AudioDevice {
    std::wstring id, name;
    bool chosen = false; // the default one
};

/// The devices that are plugged in and switched on, by name.
std::vector<AudioDevice> audio_devices(bool microphone);
/// Makes a device the default. Calls go there too, unless another device was chosen for them. The value is an
/// HRESULT, 0 when it worked. Windows documents no way to do this: see the interface in audio.cpp.
long choose_audio_device(bool microphone, const std::wstring& id);

} // namespace wincpp::settings
