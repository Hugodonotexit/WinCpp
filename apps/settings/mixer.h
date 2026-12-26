// The volume of each program that plays sound on the default output, as Windows keeps it. COM must be started on the
// calling thread.
#pragma once
#include <string>
#include <vector>

namespace wincpp::settings {

struct AppVolume {
    std::wstring id, name; // of the session; what the program calls itself
    float level = 0;       // 0..1, of the output's own volume
    bool muted = false;
};

/// The programs that have sound open, Windows' own sounds first. One entry for a program with several sessions.
std::vector<AppVolume> app_volumes();
/// Sets the level of every session of that program and ends its mute. False when it is gone.
bool set_app_volume(const std::wstring& id, float level);

} // namespace wincpp::settings
