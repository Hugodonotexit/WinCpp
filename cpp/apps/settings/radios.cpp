#include "radios.h"

#include <windows.h>

#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Devices.Radios.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>

namespace wincpp::settings {

using namespace winrt::Windows::Devices;
namespace wr = winrt::Windows::Devices::Radios; // not by its own name: this file has a struct called Radios
using Enumeration::DeviceInformation;
using Enumeration::DevicePairingKinds;
using Enumeration::DevicePairingResultStatus;

static_assert(static_cast<int>(DevicePairingResultStatus::Paired) == 0 && static_cast<int>(DevicePairingResultStatus::AlreadyPaired) == 3
    && static_cast<int>(DevicePairingResultStatus::ConnectionRejected) == 4 && static_cast<int>(DevicePairingResultStatus::AuthenticationNotAllowed) == 8
    && static_cast<int>(DevicePairingResultStatus::AuthenticationFailure) == 9 && static_cast<int>(DevicePairingResultStatus::PairingCanceled) == 14
    && static_cast<int>(DevicePairingResultStatus::RequiredHandlerNotRegistered) == 16 && static_cast<int>(DevicePairingResultStatus::RejectedByHandler) == 17);

namespace {

std::vector<wr::Radio> all_radios() {
    std::vector<wr::Radio> out;
    try {
        (void)wr::Radio::RequestAccessAsync().get();
        for (const wr::Radio& radio : wr::Radio::GetRadiosAsync().get()) {
            out.push_back(radio);
        }
    } catch (const winrt::hresult_error&) { // no radio service: a PC without radios
    }
    return out;
}

bool is_on(const wr::Radio& radio) {
    try {
        return radio.State() == wr::RadioState::On;
    } catch (const winrt::hresult_error&) {
        return false;
    }
}

std::optional<wr::RadioKind> kind_of(const wr::Radio& radio) {
    try {
        return radio.Kind();
    } catch (const winrt::hresult_error&) {
        return std::nullopt;
    }
}

void switch_radio(const wr::Radio& radio, bool on) {
    try {
        (void)radio.SetStateAsync(on ? wr::RadioState::On : wr::RadioState::Off).get();
    } catch (const winrt::hresult_error&) { // refused (a hardware switch, policy): the next reading shows the truth
    }
}

std::vector<BtDevice> list_devices(bool paired) {
    std::vector<BtDevice> out;
    try {
        const winrt::hstring selector = Bluetooth::BluetoothDevice::GetDeviceSelectorFromPairingState(paired);
        for (const DeviceInformation& found : DeviceInformation::FindAllAsync(selector).get()) {
            BtDevice device{std::wstring(found.Id()), std::wstring(found.Name())};
            if (paired) {
                try {
                    const Bluetooth::BluetoothDevice bluetooth = Bluetooth::BluetoothDevice::FromIdAsync(found.Id()).get();
                    device.connected = bluetooth != nullptr && bluetooth.ConnectionStatus() == Bluetooth::BluetoothConnectionStatus::Connected;
                } catch (const winrt::hresult_error&) {
                }
            }
            out.push_back(std::move(device));
        }
    } catch (const winrt::hresult_error&) {
    }
    return sorted_devices(std::move(out));
}

std::wstring with_pin(std::wstring text, const std::wstring& pin) {
    if (const auto at = text.find(L"{0}"); at != std::wstring::npos) {
        text.replace(at, 3, pin);
    }
    return text;
}

} // namespace

void radio_thread_init() {
    try {
        winrt::init_apartment(); // multi-threaded: the waits below are not allowed on a window's thread
    } catch (const winrt::hresult_error&) {
    }
}

Radios read_radios() {
    Radios out;
    std::vector<bool> states;
    for (const auto& radio : all_radios()) {
        const bool on = is_on(radio);
        states.push_back(on);
        const auto kind = kind_of(radio);
        if (kind == wr::RadioKind::Bluetooth) {
            out.bluetooth = out.bluetooth.value_or(false) || on;
        } else if (kind == wr::RadioKind::WiFi) {
            out.wifi = out.wifi.value_or(false) || on;
        }
    }
    out.airplane = airplane_of(states);
    if (out.bluetooth == true) {
        out.paired = list_devices(true);
    }
    return out;
}

void set_radio(RadioKind kind, bool on) {
    const auto wanted = kind == RadioKind::bluetooth ? wr::RadioKind::Bluetooth : wr::RadioKind::WiFi;
    for (const auto& radio : all_radios()) {
        if (kind_of(radio) == wanted) {
            switch_radio(radio, on);
        }
    }
}

void set_airplane(bool on) {
    for (const auto& radio : all_radios()) {
        const auto kind = kind_of(radio);
        if (on) {
            switch_radio(radio, false);
        } else if (kind == wr::RadioKind::WiFi || kind == wr::RadioKind::Bluetooth) {
            switch_radio(radio, true);
        }
    }
}

std::vector<BtDevice> nearby_devices() {
    return list_devices(false);
}

PairResult pair_device(const std::wstring& id, void* owner_window, const std::wstring& ask_pin_matches, const std::wstring& show_pin) {
    try {
        const DeviceInformation info = DeviceInformation::CreateFromIdAsync(id).get();
        const auto custom = info.Pairing().Custom();
        const HWND owner = static_cast<HWND>(owner_window);
        const auto token = custom.PairingRequested([&](const auto&, const Enumeration::DevicePairingRequestedEventArgs& args) {
            try {
                const std::wstring pin(args.Pin());
                switch (args.PairingKind()) {
                case DevicePairingKinds::ConfirmOnly: // the user asked for this pairing a moment ago
                    args.Accept();
                    break;
                case DevicePairingKinds::ConfirmPinMatch: // both sides show a number: only the user can say that they match
                    if (MessageBoxW(owner, with_pin(ask_pin_matches, pin).c_str(), L"WinCpp", MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_SETFOREGROUND) == IDYES) {
                        args.Accept();
                    }
                    break;
                case DevicePairingKinds::DisplayPin: // the number is typed on the device
                    args.Accept();
                    MessageBoxW(owner, with_pin(show_pin, pin).c_str(), L"WinCpp", MB_ICONINFORMATION | MB_SETFOREGROUND);
                    break;
                default: // a PIN to type here: not offered, the pairing ends as refused by the handler
                    break;
                }
            } catch (const winrt::hresult_error&) {
            }
        });
        const auto result = custom.PairAsync(DevicePairingKinds::ConfirmOnly | DevicePairingKinds::DisplayPin | DevicePairingKinds::ConfirmPinMatch).get();
        custom.PairingRequested(token);
        const int status = static_cast<int>(result.Status());
        return {pair_outcome(status), status, {}};
    } catch (const winrt::hresult_error& e) {
        return {PairOutcome::failed, static_cast<int>(e.code()), std::wstring(e.message())};
    }
}

UnpairResult unpair_device(const std::wstring& id) {
    try {
        const DeviceInformation info = DeviceInformation::CreateFromIdAsync(id).get();
        const auto result = info.Pairing().UnpairAsync().get();
        return {result.Status() == Enumeration::DeviceUnpairingResultStatus::Unpaired, {}};
    } catch (const winrt::hresult_error& e) {
        return {false, std::wstring(e.message())};
    }
}

} // namespace wincpp::settings
