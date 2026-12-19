#include "audio.h"

#include <algorithm>

#include <windows.h>

#include <mmdeviceapi.h> // first: the property-key header below needs its types

#include <endpointvolume.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wil/com.h>
#include <wil/resource.h>

namespace wincpp::settings {

namespace {

wil::com_ptr_nothrow<IMMDevice> device(bool microphone) {
    wil::com_ptr_nothrow<IMMDeviceEnumerator> all;
    wil::com_ptr_nothrow<IMMDevice> found;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all)))) {
        all->GetDefaultAudioEndpoint(microphone ? eCapture : eRender, eConsole, &found);
    }
    return found;
}

wil::com_ptr_nothrow<IAudioEndpointVolume> control(IMMDevice* of) {
    wil::com_ptr_nothrow<IAudioEndpointVolume> volume;
    if (of != nullptr) {
        of->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(volume.put()));
    }
    return volume;
}

} // namespace

std::optional<Endpoint> endpoint(bool microphone) {
    const auto found = device(microphone);
    const auto volume = control(found.get());
    if (!volume) {
        return std::nullopt;
    }
    Endpoint out;
    wil::com_ptr_nothrow<IPropertyStore> properties;
    if (SUCCEEDED(found->OpenPropertyStore(STGM_READ, &properties))) {
        wil::unique_prop_variant name;
        if (SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &name)) && name.vt == VT_LPWSTR && name.pwszVal != nullptr) {
            out.name = name.pwszVal;
        }
    }
    float level = 0;
    BOOL muted = FALSE;
    if (FAILED(volume->GetMasterVolumeLevelScalar(&level)) || FAILED(volume->GetMute(&muted))) {
        return std::nullopt;
    }
    out.volume = std::clamp(level, 0.0F, 1.0F);
    out.muted = muted != FALSE;
    return out;
}

bool set_volume(bool microphone, float volume) {
    const auto found = control(device(microphone).get());
    return found && SUCCEEDED(found->SetMasterVolumeLevelScalar(std::clamp(volume, 0.0F, 1.0F), nullptr));
}

bool set_muted(bool microphone, bool muted) {
    const auto found = control(device(microphone).get());
    return found && SUCCEEDED(found->SetMute(muted ? TRUE : FALSE, nullptr));
}

} // namespace wincpp::settings
