#include "setradio.h"

#include <algorithm>
#include <cwctype>

namespace wincpp::settings {

namespace {

std::wstring lower(std::wstring text) {
    std::transform(text.begin(), text.end(), text.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return text;
}

bool blank(const std::wstring& text) {
    return std::all_of(text.begin(), text.end(), [](wchar_t c) { return std::iswspace(c) != 0; });
}

} // namespace

std::vector<BtDevice> sorted_devices(std::vector<BtDevice> devices) {
    devices.erase(std::remove_if(devices.begin(), devices.end(), [](const BtDevice& d) { return blank(d.name); }), devices.end());
    std::stable_sort(devices.begin(), devices.end(), [](const BtDevice& a, const BtDevice& b) { return a.connected != b.connected ? a.connected : lower(a.name) < lower(b.name); });
    return devices;
}

std::optional<bool> airplane_of(const std::vector<bool>& radios_on) noexcept {
    if (radios_on.empty()) {
        return std::nullopt;
    }
    return std::none_of(radios_on.begin(), radios_on.end(), [](bool on) { return on; });
}

PairOutcome pair_outcome(int status) noexcept {
    switch (status) {
    case 0: return PairOutcome::paired;
    case 3: return PairOutcome::already_paired;
    case 4: // connection rejected
    case 8: // authentication not allowed
    case 9: return PairOutcome::refused; // authentication failure
    case 16: // no handler for this kind of pairing
    case 17: return PairOutcome::needs_typed_pin; // or the PIN shown was not confirmed
    case 14: return PairOutcome::cancelled;
    default: return PairOutcome::failed;
    }
}

} // namespace wincpp::settings
