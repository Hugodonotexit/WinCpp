// The displays attached to the desktop: mode, orientation, scale and HDR. A mode or orientation is first set for
// this run only (not saved, gone when the program ends); `save` keeps it, revert() goes back to the saved one.
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "setdisplay.h"

namespace wincpp::settings {

struct Display {
    std::wstring device; // Windows' name, "\\.\DISPLAY1"
    std::wstring name;   // the monitor's own name; empty when it has none
    bool primary = false;
};
std::vector<Display> displays();

std::optional<Mode> current_mode(const std::wstring& device);
/// Every 32-bit mode the display reports, once each.
std::vector<Mode> modes(const std::wstring& device);
/// 0 landscape, 1 portrait, 2 landscape flipped, 3 portrait flipped.
std::optional<unsigned> orientation(const std::wstring& device);

/// Both ask Windows first whether the driver can do it; nothing on the screen changes when it cannot.
bool apply_mode(const std::wstring& device, Mode mode, bool save);
bool set_orientation(const std::wstring& device, unsigned orientation, bool save);
/// Back to the saved settings of every display.
void revert();

struct Scales {
    std::vector<std::uint32_t> percents;
    std::size_t current = 0;
};
/// The scales the display offers. Not a documented call (see display.cpp); nothing when Windows does not answer.
std::optional<Scales> scales(const std::wstring& device);
bool set_scale(const std::wstring& device, std::size_t index);

/// Nothing: the display cannot do HDR.
std::optional<bool> hdr(const std::wstring& device);
bool set_hdr(const std::wstring& device, bool on);

} // namespace wincpp::settings
