#include "mixer.h"

#include <algorithm>
#include <functional>

#include <windows.h>

#include <audiopolicy.h>
#include <mmdeviceapi.h>
#include <shlwapi.h>
#include <wil/com.h>
#include <wil/resource.h>

#include <wincpp/text.h>

namespace wincpp::settings {

namespace {

/// What a program's file says it is, else the file's name without ".exe".
std::wstring name_of(DWORD pid, std::wstring& path) {
    const wil::unique_process_handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    wchar_t file[MAX_PATH * 2] = {};
    DWORD length = MAX_PATH * 2;
    if (!process || !QueryFullProcessImageNameW(process.get(), 0, file, &length)) {
        return {};
    }
    path = file;
    DWORD unused = 0;
    if (const DWORD size = GetFileVersionInfoSizeW(file, &unused); size != 0) {
        std::vector<BYTE> data(size);
        struct Language {
            WORD language, page;
        }* known = nullptr;
        UINT bytes = 0;
        if (GetFileVersionInfoW(file, 0, size, data.data()) && VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&known), &bytes) && bytes >= sizeof(Language)) {
            wchar_t entry[64] = {};
            wchar_t* text = nullptr;
            swprintf_s(entry, L"\\StringFileInfo\\%04x%04x\\FileDescription", known->language, known->page);
            if (VerQueryValueW(data.data(), entry, reinterpret_cast<void**>(&text), &bytes) && bytes > 1 && text[0] != L'\0') {
                return text;
            }
        }
    }
    std::wstring name = PathFindFileNameW(file);
    if (const std::size_t dot = name.rfind(L'.'); dot != std::wstring::npos) {
        name.resize(dot);
    }
    return name;
}

/// Calls `each` with every session of the default output that has not ended, and its id: the program's path.
void sessions(const std::function<void(IAudioSessionControl2*, const std::wstring& id, const std::wstring& name)>& each) {
    wil::com_ptr_nothrow<IMMDeviceEnumerator> all;
    wil::com_ptr_nothrow<IMMDevice> device;
    wil::com_ptr_nothrow<IAudioSessionManager2> manager;
    wil::com_ptr_nothrow<IAudioSessionEnumerator> list;
    int count = 0;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all))) || FAILED(all->GetDefaultAudioEndpoint(eRender, eConsole, &device)) ||
        FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(manager.put()))) || FAILED(manager->GetSessionEnumerator(&list)) ||
        FAILED(list->GetCount(&count))) {
        return;
    }
    for (int i = 0; i < count; ++i) {
        wil::com_ptr_nothrow<IAudioSessionControl> one;
        AudioSessionState state = AudioSessionStateExpired;
        if (FAILED(list->GetSession(i, &one)) || FAILED(one->GetState(&state)) || state == AudioSessionStateExpired) {
            continue;
        }
        const auto control = one.try_query<IAudioSessionControl2>();
        if (!control) {
            continue;
        }
        if (control->IsSystemSoundsSession() == S_OK) {
            each(control.get(), L"system", std::wstring(t(Text::sq_system_sounds)));
            continue;
        }
        DWORD pid = 0;
        std::wstring path;
        if (SUCCEEDED(control->GetProcessId(&pid)) && pid != 0) {
            if (const std::wstring name = name_of(pid, path); !name.empty()) {
                each(control.get(), path, name);
            }
        }
    }
}

} // namespace

std::vector<AppVolume> app_volumes() {
    std::vector<AppVolume> out;
    sessions([&out](IAudioSessionControl2* session, const std::wstring& id, const std::wstring& name) {
        const auto volume = wil::try_com_query_nothrow<ISimpleAudioVolume>(session);
        AppVolume entry{id, name};
        BOOL muted = FALSE;
        if (volume && SUCCEEDED(volume->GetMasterVolume(&entry.level)) && SUCCEEDED(volume->GetMute(&muted)) && std::none_of(out.begin(), out.end(), [&id](const AppVolume& known) { return known.id == id; })) {
            entry.muted = muted != FALSE;
            out.push_back(std::move(entry));
        }
    });
    std::sort(out.begin(), out.end(), [](const AppVolume& a, const AppVolume& b) {
        const bool own_a = a.id == L"system", own_b = b.id == L"system";
        return own_a != own_b ? own_a : StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0;
    });
    return out;
}

bool set_app_volume(const std::wstring& id, float level) {
    bool any = false;
    sessions([&](IAudioSessionControl2* session, const std::wstring& one, const std::wstring&) {
        if (one != id) {
            return;
        }
        if (const auto volume = wil::try_com_query_nothrow<ISimpleAudioVolume>(session)) {
            any = SUCCEEDED(volume->SetMasterVolume(std::clamp(level, 0.0F, 1.0F), nullptr)) && SUCCEEDED(volume->SetMute(FALSE, nullptr)) || any;
        }
    });
    return any;
}

} // namespace wincpp::settings
