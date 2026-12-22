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

/// What Windows' own sound settings set the default device with. It is in no header and no documentation, but has been
/// the same since Windows 7, and other switchers rely on it. Only SetDefaultEndpoint is called; the ones before it
/// keep its place in the table. A Windows without it answers CoCreateInstance with an error.
struct __declspec(novtable) __declspec(uuid("f8679f50-850a-41cf-9c72-430f290290c8")) IPolicyConfig : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat() = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode() = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue() = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR id, ERole role) = 0;
};
constexpr CLSID kPolicyConfigClient = {0x870af99c, 0x171d, 0x4f9e, {0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9}};

std::wstring id_of(IMMDevice* of) {
    wil::unique_cotaskmem_string id;
    return of != nullptr && SUCCEEDED(of->GetId(&id)) ? std::wstring(id.get()) : std::wstring();
}

std::wstring name_of(IMMDevice* of) {
    wil::com_ptr_nothrow<IPropertyStore> properties;
    if (SUCCEEDED(of->OpenPropertyStore(STGM_READ, &properties))) {
        wil::unique_prop_variant name;
        if (SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &name)) && name.vt == VT_LPWSTR && name.pwszVal != nullptr) {
            return name.pwszVal;
        }
    }
    return {};
}

wil::com_ptr_nothrow<IMMDevice> device(bool microphone, ERole role = eConsole) {
    wil::com_ptr_nothrow<IMMDeviceEnumerator> all;
    wil::com_ptr_nothrow<IMMDevice> found;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all)))) {
        all->GetDefaultAudioEndpoint(microphone ? eCapture : eRender, role, &found);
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
    out.name = name_of(found.get());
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

std::vector<AudioDevice> audio_devices(bool microphone) {
    std::vector<AudioDevice> out;
    wil::com_ptr_nothrow<IMMDeviceEnumerator> all;
    wil::com_ptr_nothrow<IMMDeviceCollection> active;
    UINT count = 0;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all))) ||
        FAILED(all->EnumAudioEndpoints(microphone ? eCapture : eRender, DEVICE_STATE_ACTIVE, &active)) || FAILED(active->GetCount(&count))) {
        return out;
    }
    const std::wstring now = id_of(device(microphone).get());
    for (UINT i = 0; i < count; ++i) {
        wil::com_ptr_nothrow<IMMDevice> one;
        if (FAILED(active->Item(i, &one))) {
            continue;
        }
        AudioDevice entry{id_of(one.get()), name_of(one.get()), false};
        entry.chosen = !entry.id.empty() && entry.id == now;
        if (!entry.id.empty()) {
            out.push_back(std::move(entry));
        }
    }
    std::sort(out.begin(), out.end(), [](const AudioDevice& a, const AudioDevice& b) { return CompareStringOrdinal(a.name.c_str(), -1, b.name.c_str(), -1, TRUE) == CSTR_LESS_THAN; });
    return out;
}

long choose_audio_device(bool microphone, const std::wstring& id) {
    wil::com_ptr_nothrow<IPolicyConfig> policy;
    if (const HRESULT hr = CoCreateInstance(kPolicyConfigClient, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&policy)); FAILED(hr)) {
        return hr;
    }
    const bool calls_too = id_of(device(microphone, eCommunications).get()) == id_of(device(microphone).get());
    for (const ERole role : {eConsole, eMultimedia, eCommunications}) {
        if (role == eCommunications && !calls_too) {
            continue; // a headset chosen for calls stays theirs
        }
        if (const HRESULT hr = policy->SetDefaultEndpoint(id.c_str(), role); FAILED(hr)) {
            return hr;
        }
    }
    return S_OK;
}

} // namespace wincpp::settings
