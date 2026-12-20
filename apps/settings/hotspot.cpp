#include "hotspot.h"

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Networking.Connectivity.h>
#include <winrt/Windows.Networking.NetworkOperators.h>

namespace wincpp::settings {

namespace {

using winrt::Windows::Networking::Connectivity::NetworkInformation;
using winrt::Windows::Networking::NetworkOperators::NetworkOperatorTetheringManager;
using winrt::Windows::Networking::NetworkOperators::TetheringOperationalState;
using winrt::Windows::Networking::NetworkOperators::TetheringOperationStatus;

/// Null when there is no connection to share.
NetworkOperatorTetheringManager manager() {
    const auto profile = NetworkInformation::GetInternetConnectionProfile();
    return profile ? NetworkOperatorTetheringManager::CreateFromConnectionProfile(profile) : nullptr;
}

Hotspot read(std::wstring note, bool failed) {
    Hotspot out;
    out.note = std::move(note);
    out.failed = failed;
    try {
        const auto hotspot = manager();
        if (!hotspot) {
            return out;
        }
        const auto state = hotspot.TetheringOperationalState();
        if (state == TetheringOperationalState::On || state == TetheringOperationalState::InTransition) {
            out.on = true;
        } else if (state == TetheringOperationalState::Off) {
            out.on = false;
        }
        const auto access = hotspot.GetCurrentAccessPointConfiguration();
        out.name = access.Ssid();
        out.password = access.Passphrase();
    } catch (const winrt::hresult_error&) {
        // a PC without the feature: the rows say that there is nothing to share
    }
    return out;
}

} // namespace

Hotspot read_hotspot() {
    return read({}, false);
}

Hotspot switch_hotspot(bool on) {
    try {
        const auto hotspot = manager();
        if (!hotspot) {
            return read({}, true);
        }
        const auto result = (on ? hotspot.StartTetheringAsync() : hotspot.StopTetheringAsync()).get();
        if (result.Status() == TetheringOperationStatus::Success) {
            return read({}, false);
        }
        return read(std::wstring(result.AdditionalErrorMessage()), true);
    } catch (const winrt::hresult_error& error) {
        return read(std::wstring(error.message()), true);
    }
}

Hotspot configure_hotspot(const std::optional<std::wstring>& name, const std::optional<std::wstring>& password) {
    try {
        const auto hotspot = manager();
        if (!hotspot) {
            return read({}, true);
        }
        const auto access = hotspot.GetCurrentAccessPointConfiguration();
        if (name) {
            access.Ssid(*name);
        }
        if (password) {
            access.Passphrase(*password);
        }
        hotspot.ConfigureAccessPointAsync(access).get();
        return read({}, false);
    } catch (const winrt::hresult_error& error) {
        return read(std::wstring(error.message()), true);
    }
}

} // namespace wincpp::settings
