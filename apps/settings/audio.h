// The speakers and the microphone Windows uses by default: their name, volume and mute, through Core Audio.
// COM must be started on the calling thread.
#pragma once
#include <optional>
#include <string>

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

} // namespace wincpp::settings
