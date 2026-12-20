#include "btaudio.h"

#include <windows.h>

#include <devicetopology.h>
#include <mmdeviceapi.h>

#include <ks.h>
#include <ksmedia.h>

#include <wil/com.h>
#include <wil/resource.h>

#include "setradio.h"

namespace wincpp::settings {

std::size_t connect_bt_audio(const std::wstring& device_id) {
    const std::wstring address = bt_address(device_id);
    if (address.empty()) {
        return 0;
    }
    const auto enumerator = wil::CoCreateInstanceNoThrow<IMMDeviceEnumerator>(__uuidof(MMDeviceEnumerator));
    wil::com_ptr_nothrow<IMMDeviceCollection> endpoints;
    // a headset that is paired but not connected has its sound devices listed as unplugged
    if (!enumerator || FAILED(enumerator->EnumAudioEndpoints(eAll, DEVICE_STATE_ACTIVE | DEVICE_STATE_UNPLUGGED, &endpoints))) {
        return 0;
    }
    UINT count = 0;
    endpoints->GetCount(&count);
    std::size_t asked = 0;
    for (UINT i = 0; i < count; ++i) {
        wil::com_ptr_nothrow<IMMDevice> endpoint;
        wil::com_ptr_nothrow<IDeviceTopology> topology;
        wil::com_ptr_nothrow<IConnector> connector;
        wil::unique_cotaskmem_string driver_id;
        if (FAILED(endpoints->Item(i, &endpoint)) || FAILED(endpoint->Activate(__uuidof(IDeviceTopology), CLSCTX_ALL, nullptr, topology.put_void())) ||
            FAILED(topology->GetConnector(0, &connector)) || FAILED(connector->GetDeviceIdConnectedTo(&driver_id)) || !driver_id) {
            continue;
        }
        if (!path_has_address(driver_id.get(), address)) {
            continue; // another device's speakers
        }
        wil::com_ptr_nothrow<IMMDevice> driver;
        wil::com_ptr_nothrow<IKsControl> control;
        if (FAILED(enumerator->GetDevice(driver_id.get(), &driver)) || FAILED(driver->Activate(__uuidof(IKsControl), CLSCTX_ALL, nullptr, control.put_void()))) {
            continue;
        }
        // the Bluetooth audio driver's documented "connect now" (ksmedia.h, KSPROPSETID_BtAudio)
        KSPROPERTY reconnect = {};
        reconnect.Set = KSPROPSETID_BtAudio;
        reconnect.Id = KSPROPERTY_ONESHOT_RECONNECT;
        reconnect.Flags = KSPROPERTY_TYPE_GET;
        ULONG returned = 0;
        if (SUCCEEDED(control->KsProperty(&reconnect, sizeof(reconnect), nullptr, 0, &returned))) {
            ++asked;
        }
    }
    return asked;
}

} // namespace wincpp::settings
