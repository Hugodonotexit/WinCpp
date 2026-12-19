// The Wi-Fi and Ethernet cards with their addresses and whether Windows sees the internet through each.
// Read-only. COM must be started on the calling thread.
#pragma once
#include <vector>

#include "setdisplay.h"

namespace wincpp::settings {

/// Real network cards only (no Hyper-V switches, VPN or Wi-Fi Direct adapters), connected ones first.
std::vector<Adapter> adapters();

} // namespace wincpp::settings
