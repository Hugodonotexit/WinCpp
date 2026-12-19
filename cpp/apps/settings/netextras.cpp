#include "netextras.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <thread>

#include <windows.h>

#include <ras.h>
#include <raserror.h>
#include <shlobj.h>
#include <wininet.h>

#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/registry.h>

#include "setnet.h"

namespace wincpp::settings {

namespace {

constexpr wchar_t kInternet[] = LR"(HKCU\Software\Microsoft\Windows\CurrentVersion\Internet Settings)";
constexpr wchar_t kRun[] = LR"(HKCU\Software\Microsoft\Windows\CurrentVersion\Run)";
constexpr wchar_t kNightRun[] = L"WinCppNightLight";

std::wstring text_value(const wchar_t* name) {
    const auto value = reg_read(kInternet, name);
    return value && value.value() ? reg_as_string(*value.value()).value_or(std::wstring()) : std::wstring();
}

unsigned long save(const wchar_t* name, const RegValue& value) {
    const auto done = reg_write(kInternet, name, value);
    InternetSetOptionW(nullptr, INTERNET_OPTION_SETTINGS_CHANGED, nullptr, 0);
    InternetSetOptionW(nullptr, INTERNET_OPTION_REFRESH, nullptr, 0);
    return done ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
}

std::wstring user_book() {
    wil::unique_cotaskmem_string roaming;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming))) {
        return {};
    }
    const std::filesystem::path file = std::filesystem::path(roaming.get()) / L"Microsoft" / L"Network" / L"Connections" / L"Pbk" / L"rasphone.pbk";
    std::error_code ec;
    return std::filesystem::is_regular_file(file, ec) ? file.native() : std::wstring();
}

std::vector<std::wstring> entries(const std::wstring& book) {
    std::vector<RASENTRYNAMEW> names(1);
    names[0].dwSize = sizeof(RASENTRYNAMEW);
    DWORD bytes = sizeof(RASENTRYNAMEW), count = 0;
    const wchar_t* const file = book.empty() ? nullptr : book.c_str();
    DWORD code = RasEnumEntriesW(nullptr, file, names.data(), &bytes, &count);
    if (code == ERROR_BUFFER_TOO_SMALL) {
        names.assign(bytes / sizeof(RASENTRYNAMEW) + 1, RASENTRYNAMEW{});
        for (RASENTRYNAMEW& name : names) {
            name.dwSize = sizeof(RASENTRYNAMEW);
        }
        bytes = static_cast<DWORD>(names.size() * sizeof(RASENTRYNAMEW));
        code = RasEnumEntriesW(nullptr, file, names.data(), &bytes, &count);
    }
    std::vector<std::wstring> out;
    for (DWORD i = 0; code == ERROR_SUCCESS && i < count && i < names.size(); ++i) {
        out.emplace_back(names[i].szEntryName);
    }
    return out;
}

std::vector<RASCONNW> connections() {
    std::vector<RASCONNW> live(1);
    live[0].dwSize = sizeof(RASCONNW);
    DWORD bytes = sizeof(RASCONNW), count = 0;
    DWORD code = RasEnumConnectionsW(live.data(), &bytes, &count);
    if (code == ERROR_BUFFER_TOO_SMALL) {
        live.assign(bytes / sizeof(RASCONNW) + 1, RASCONNW{});
        for (RASCONNW& one : live) {
            one.dwSize = sizeof(RASCONNW);
        }
        bytes = static_cast<DWORD>(live.size() * sizeof(RASCONNW));
        code = RasEnumConnectionsW(live.data(), &bytes, &count);
    }
    live.resize(code == ERROR_SUCCESS ? std::min<std::size_t>(count, live.size()) : 0);
    return live;
}

/// Calls `use` with a device context of each display of the desktop.
template <typename Use>
void each_display(Use use) {
    DISPLAY_DEVICEW device = {sizeof(device)};
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &device, 0); ++i) {
        if ((device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) != 0) {
            if (const wil::unique_hdc dc(CreateDCW(L"DISPLAY", device.DeviceName, nullptr, nullptr)); dc) {
                use(dc.get());
            }
        }
    }
}

void apply_ramp(std::uint32_t kelvin) {
    Ramp ramp = night_ramp(kelvin);
    each_display([&ramp](HDC dc) { SetDeviceGammaRamp(dc, ramp.data()); });
}

/// What each display shows now; zeros for one that does not tell.
std::vector<Ramp> shown_ramps() {
    std::vector<Ramp> out;
    each_display([&out](HDC dc) {
        Ramp ramp{};
        GetDeviceGammaRamp(dc, ramp.data());
        out.push_back(ramp);
    });
    return out;
}

} // namespace

Proxy proxy() {
    Proxy out;
    const auto on = reg_read(kInternet, L"ProxyEnable");
    out.on = on && on.value() && reg_as_dword(*on.value()).value_or(0) != 0;
    out.address = text_value(L"ProxyServer");
    out.script = text_value(L"AutoConfigURL");
    return out;
}

unsigned long set_proxy_on(bool on) {
    return save(L"ProxyEnable", reg_dword(on ? 1 : 0));
}

unsigned long set_proxy_address(std::wstring_view address) {
    if (const unsigned long code = save(L"ProxyServer", reg_sz(address)); code != ERROR_SUCCESS) {
        return code;
    }
    return set_proxy_on(!address.empty()); // an address is given to be used; without one there is nothing to use
}

unsigned long set_proxy_script(std::wstring_view address) {
    if (address.empty()) { // Windows tells "no script" by the value's absence
        const auto done = reg_delete_value(kInternet, L"AutoConfigURL");
        InternetSetOptionW(nullptr, INTERNET_OPTION_SETTINGS_CHANGED, nullptr, 0);
        InternetSetOptionW(nullptr, INTERNET_OPTION_REFRESH, nullptr, 0);
        return done ? ERROR_SUCCESS : ERROR_ACCESS_DENIED;
    }
    return save(L"AutoConfigURL", reg_sz(address));
}

std::vector<Vpn> vpns() {
    const std::vector<RASCONNW> live = connections();
    std::vector<Vpn> out;
    for (const std::wstring& book : {std::wstring(), user_book()}) {
        if (book.empty() && !out.empty()) {
            continue; // no phone book of the user's own
        }
        for (std::wstring& name : entries(book)) {
            if (std::any_of(out.begin(), out.end(), [&name](const Vpn& known) { return known.name == name; })) {
                continue;
            }
            const bool on = std::any_of(live.begin(), live.end(), [&name](const RASCONNW& one) { return name == one.szEntryName; });
            out.push_back({std::move(name), book, on});
        }
    }
    return out;
}

Dialled vpn_dial(const Vpn& vpn) {
    RASDIALPARAMSW how = {};
    how.dwSize = sizeof(how);
    vpn.name.copy(how.szEntryName, RAS_MaxEntryName);
    const wchar_t* const book = vpn.book.empty() ? nullptr : vpn.book.c_str();
    BOOL saved = FALSE;
    const auto wipe = wil::scope_exit([&how] { SecureZeroMemory(how.szPassword, sizeof(how.szPassword)); });
    DWORD code = RasGetEntryDialParamsW(book, &how, &saved);
    HRASCONN made = nullptr;
    if (code == ERROR_SUCCESS) {
        code = RasDialW(nullptr, book, &how, 0, nullptr, &made);
    }
    if (code == ERROR_SUCCESS) {
        return {};
    }
    if (made != nullptr) {
        RasHangUpW(made); // a call that failed half way still holds the line
    }
    Dialled out;
    out.code = code;
    out.no_password = code == ERROR_AUTHENTICATION_FAILURE || saved == FALSE;
    wchar_t words[256] = {};
    if (RasGetErrorStringW(code, words, 256) == ERROR_SUCCESS) {
        out.message = words;
    }
    return out;
}

bool vpn_hang_up(std::wstring_view name) {
    for (const RASCONNW& one : connections()) {
        if (name == one.szEntryName) {
            return RasHangUpW(one.hrasconn) == ERROR_SUCCESS;
        }
    }
    return false;
}

std::uint32_t night_kelvin() {
    const auto config = load_config(config_path());
    return config ? night_step(config.value().get("display", "night").value_or("0")) : 0;
}

void set_night(std::uint32_t kelvin) {
    if (auto config = load_config(config_path())) {
        config.value().set("display", "night", std::to_string(kelvin));
        (void)save_config(config_path(), config.value());
    }
    if (kelvin == 0) {
        (void)reg_delete_value(kRun, kNightRun); // the running helper sees the setting and ends by itself
        return;
    }
    const std::filesystem::path self = exe_path();
    (void)reg_write(kRun, kNightRun, reg_sz(L"\"" + self.native() + L"\" --nightlight"));
    std::wstring line = L"\"" + self.native() + L"\" --nightlight";
    STARTUPINFOW startup = {sizeof(startup)};
    wil::unique_process_information made;
    CreateProcessW(self.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &made);
}

int night_helper() {
    const wil::unique_mutex_nothrow only(CreateMutexW(nullptr, FALSE, L"Local\\WinCppNightLight"));
    if (!only || GetLastError() == ERROR_ALREADY_EXISTS) {
        return 0;
    }
    // A game going full screen or back, a change of mode and sleep all reset the colours: they are looked at four
    // times a second and put back when they changed, and every three seconds anyway for a display that does not
    // tell. The setting is read once a second.
    std::uint32_t kelvin = night_kelvin(), applied = ~0U;
    std::vector<Ramp> shown;
    auto at = std::chrono::steady_clock::now();
    for (int tick = 0;; ++tick) {
        if (tick % 4 == 0) {
            kelvin = night_kelvin();
        }
        const auto now = std::chrono::steady_clock::now();
        if (applied != kelvin || now - at >= std::chrono::seconds(3) || shown_ramps() != shown) {
            apply_ramp(kelvin);
            applied = kelvin;
            at = now;
            shown = shown_ramps(); // what the displays took, not what was asked: a driver may round it
        }
        if (kelvin == 0) {
            return 0; // the plain colours are back
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
}

} // namespace wincpp::settings
