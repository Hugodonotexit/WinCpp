#include "wifi.h"

#include <algorithm>
#include <cstring>

#include <wlanapi.h>

namespace wincpp::settings {

static_assert(dot11::kAuthOpen == DOT11_AUTH_ALGO_80211_OPEN && dot11::kAuthSharedKey == DOT11_AUTH_ALGO_80211_SHARED_KEY && dot11::kAuthWpa == DOT11_AUTH_ALGO_WPA
    && dot11::kAuthWpaPsk == DOT11_AUTH_ALGO_WPA_PSK && dot11::kAuthRsna == DOT11_AUTH_ALGO_RSNA && dot11::kAuthRsnaPsk == DOT11_AUTH_ALGO_RSNA_PSK
    && dot11::kAuthWpa3Sae == DOT11_AUTH_ALGO_WPA3_SAE && dot11::kAuthOwe == DOT11_AUTH_ALGO_OWE);
static_assert(dot11::kCipherNone == DOT11_CIPHER_ALGO_NONE && dot11::kCipherWep40 == DOT11_CIPHER_ALGO_WEP40 && dot11::kCipherTkip == DOT11_CIPHER_ALGO_TKIP
    && dot11::kCipherCcmp == DOT11_CIPHER_ALGO_CCMP && dot11::kCipherWep104 == DOT11_CIPHER_ALGO_WEP104 && dot11::kCipherWep == DOT11_CIPHER_ALGO_WEP);

namespace {

/// wlanapi.dll is loaded on first use (it is missing on Windows Server without the wireless feature).
bool api_present() {
    static const bool present = LoadLibraryExW(L"wlanapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32) != nullptr;
    return present;
}

struct Client {
    HANDLE handle = nullptr;
    std::vector<GUID> adapters;

    Client() {
        DWORD version = 0;
        if (!api_present() || WlanOpenHandle(2, nullptr, &version, &handle) != ERROR_SUCCESS) {
            handle = nullptr;
            return;
        }
        WLAN_INTERFACE_INFO_LIST* list = nullptr;
        if (WlanEnumInterfaces(handle, nullptr, &list) == ERROR_SUCCESS && list != nullptr) {
            for (DWORD i = 0; i < list->dwNumberOfItems; ++i) {
                adapters.push_back(list->InterfaceInfo[i].InterfaceGuid);
            }
            WlanFreeMemory(list);
        }
    }
    ~Client() {
        if (handle != nullptr) {
            WlanCloseHandle(handle, nullptr);
        }
    }
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;

    explicit operator bool() const noexcept { return handle != nullptr && !adapters.empty(); }
};

std::array<std::uint8_t, 16> id_of(const GUID& guid) {
    std::array<std::uint8_t, 16> id = {};
    std::memcpy(id.data(), &guid, 16);
    return id;
}

/// The name's bytes as text: UTF-8 by convention, with a mark for bytes that are not.
std::wstring ssid_text(const std::vector<std::uint8_t>& ssid) {
    if (ssid.empty()) {
        return {};
    }
    std::wstring text(ssid.size(), L'\0');
    const int length = MultiByteToWideChar(CP_UTF8, 0, reinterpret_cast<const char*>(ssid.data()), static_cast<int>(ssid.size()), text.data(), static_cast<int>(text.size()));
    text.resize(static_cast<std::size_t>(std::max(length, 0)));
    return text;
}

bool connect_on(HANDLE handle, const GUID& adapter, const std::wstring& profile) {
    WLAN_CONNECTION_PARAMETERS parameters = {};
    parameters.wlanConnectionMode = wlan_connection_mode_profile;
    parameters.strProfile = profile.c_str();
    parameters.dot11BssType = dot11_BSS_type_infrastructure;
    return WlanConnect(handle, &adapter, &parameters, nullptr) == ERROR_SUCCESS;
}

HWND g_watcher = nullptr;
UINT g_message = 0;

void WINAPI on_event(WLAN_NOTIFICATION_DATA* data, void*) {
    if (data == nullptr || data->NotificationSource != WLAN_NOTIFICATION_SOURCE_ACM) {
        return;
    }
    switch (data->NotificationCode) {
    case wlan_notification_acm_connection_complete:
        if (data->pData != nullptr && data->dwDataSize >= sizeof(WLAN_CONNECTION_NOTIFICATION_DATA)) {
            PostMessageW(g_watcher, g_message, kWifiConnected, static_cast<LPARAM>(static_cast<const WLAN_CONNECTION_NOTIFICATION_DATA*>(data->pData)->wlanReasonCode));
        }
        break;
    case wlan_notification_acm_scan_complete:
    case wlan_notification_acm_scan_fail:
    case wlan_notification_acm_disconnected:
    case wlan_notification_acm_interface_arrival:
    case wlan_notification_acm_interface_removal:
        PostMessageW(g_watcher, g_message, kWifiChanged, 0);
        break;
    default:
        break;
    }
}

} // namespace

bool wifi_present() {
    return static_cast<bool>(Client());
}

WifiList wifi_networks() {
    WifiList out;
    const Client client;
    if (!client) {
        return out;
    }
    std::vector<Network> all;
    for (const GUID& adapter : client.adapters) {
        WLAN_AVAILABLE_NETWORK_LIST* list = nullptr;
        const DWORD code = WlanGetAvailableNetworkList(client.handle, &adapter, 0, nullptr, &list);
        out.denied = out.denied || code == ERROR_ACCESS_DENIED;
        if (code != ERROR_SUCCESS || list == nullptr) {
            continue;
        }
        for (DWORD i = 0; i < list->dwNumberOfItems; ++i) {
            const WLAN_AVAILABLE_NETWORK& found = list->Network[i];
            if (found.dot11BssType != dot11_BSS_type_infrastructure) {
                continue;
            }
            Network n;
            n.ssid.assign(found.dot11Ssid.ucSSID, found.dot11Ssid.ucSSID + std::min<ULONG>(found.dot11Ssid.uSSIDLength, DOT11_SSID_MAX_LENGTH));
            n.name = ssid_text(n.ssid);
            n.quality = std::min<unsigned>(found.wlanSignalQuality, 100);
            n.connected = (found.dwFlags & WLAN_AVAILABLE_NETWORK_CONNECTED) != 0;
            if ((found.dwFlags & WLAN_AVAILABLE_NETWORK_HAS_PROFILE) != 0) {
                n.profile = std::wstring(found.strProfileName, wcsnlen(found.strProfileName, std::size(found.strProfileName)));
            }
            n.security = security_of(found.bSecurityEnabled != FALSE, found.dot11DefaultAuthAlgorithm, found.dot11DefaultCipherAlgorithm);
            n.adapter = id_of(adapter);
            all.push_back(std::move(n));
        }
        WlanFreeMemory(list);
    }
    out.networks = tidy(std::move(all));
    return out;
}

std::optional<WifiRadio> wifi_radio() {
    const Client client;
    if (!client) {
        return std::nullopt;
    }
    WifiRadio out;
    bool any = false;
    for (const GUID& adapter : client.adapters) {
        DWORD size = 0;
        void* data = nullptr;
        WLAN_OPCODE_VALUE_TYPE type = wlan_opcode_value_type_invalid;
        if (WlanQueryInterface(client.handle, &adapter, wlan_intf_opcode_radio_state, nullptr, &size, &data, &type) != ERROR_SUCCESS || data == nullptr) {
            continue;
        }
        if (size >= sizeof(WLAN_RADIO_STATE)) {
            const auto* state = static_cast<const WLAN_RADIO_STATE*>(data);
            for (DWORD i = 0; i < std::min<DWORD>(state->dwNumberOfPhys, 64); ++i) {
                out.software_on = out.software_on || state->PhyRadioState[i].dot11SoftwareRadioState == dot11_radio_state_on;
                out.hardware_on = out.hardware_on && state->PhyRadioState[i].dot11HardwareRadioState == dot11_radio_state_on;
            }
            any = true;
        }
        WlanFreeMemory(data);
    }
    return any ? std::optional<WifiRadio>(out) : std::nullopt;
}

void wifi_scan() {
    const Client client;
    for (const GUID& adapter : client.adapters) {
        WlanScan(client.handle, &adapter, nullptr, nullptr, nullptr);
    }
}

bool wifi_connect(const std::wstring& profile, const std::array<std::uint8_t, 16>& adapter) {
    const Client client;
    for (const GUID& known : client.adapters) {
        if (id_of(known) == adapter) {
            return connect_on(client.handle, known, profile);
        }
    }
    return false; // the adapter went away
}

std::vector<Network> wifi_known() {
    std::vector<Network> out;
    const Client client;
    for (const GUID& adapter : client.adapters) {
        WLAN_PROFILE_INFO_LIST* list = nullptr;
        if (WlanGetProfileList(client.handle, &adapter, nullptr, &list) != ERROR_SUCCESS || list == nullptr) {
            continue;
        }
        for (DWORD i = 0; i < list->dwNumberOfItems; ++i) {
            const std::wstring name = list->ProfileInfo[i].strProfileName;
            if (std::none_of(out.begin(), out.end(), [&name](const Network& one) { return one.name == name; })) {
                Network known;
                known.name = name;
                known.profile = name;
                known.adapter = id_of(adapter);
                out.push_back(std::move(known));
            }
        }
        WlanFreeMemory(list);
    }
    return out;
}

bool wifi_disconnect() {
    const Client client;
    bool any = false;
    for (const GUID& adapter : client.adapters) {
        any = WlanDisconnect(client.handle, &adapter, nullptr) == ERROR_SUCCESS || any;
    }
    return any;
}

bool wifi_forget(const std::wstring& profile) {
    const Client client;
    bool any = false;
    for (const GUID& adapter : client.adapters) {
        any = WlanDeleteProfile(client.handle, &adapter, profile.c_str(), nullptr) == ERROR_SUCCESS || any;
    }
    return any;
}

WifiAddResult wifi_add_and_connect(const Network& network, std::wstring key) {
    const auto wipe = [](std::wstring& text) { SecureZeroMemory(text.data(), text.size() * sizeof(wchar_t)); }; // the password is in there
    if (!network.security) {
        wipe(key);
        return {WifiAdd::refused};
    }
    const KeyCheck kind = check_key(*network.security, key);
    if (kind == KeyCheck::bad_wep || kind == KeyCheck::bad_password) {
        wipe(key);
        return {WifiAdd::bad_key, kind};
    }
    const Client client;
    const GUID* adapter = nullptr;
    for (const GUID& known : client.adapters) {
        if (adapter == nullptr || id_of(known) == network.adapter) {
            adapter = &known;
        }
    }
    if (!client || adapter == nullptr) {
        wipe(key);
        return {WifiAdd::no_adapter};
    }
    std::wstring xml = profile_xml(network.name, network.ssid, *network.security, key, kind);
    wipe(key);
    DWORD reason = 0;
    const DWORD code = WlanSetProfile(client.handle, adapter, 0, xml.c_str(), nullptr, FALSE, nullptr, &reason);
    wipe(xml);
    if (code == ERROR_ACCESS_DENIED) {
        return {WifiAdd::policy};
    }
    if (code == ERROR_ALREADY_EXISTS) {
        return {WifiAdd::exists};
    }
    if (code != ERROR_SUCCESS) {
        return {WifiAdd::refused, kind, wifi_reason(reason)};
    }
    if (!connect_on(client.handle, *adapter, network.name)) {
        WlanDeleteProfile(client.handle, adapter, network.name.c_str(), nullptr);
        return {WifiAdd::not_started};
    }
    return {WifiAdd::started};
}

std::wstring wifi_reason(unsigned long code) {
    wchar_t text[512] = {};
    if (api_present() && WlanReasonCodeToString(code, static_cast<DWORD>(std::size(text)), text, nullptr) == ERROR_SUCCESS && text[0] != L'\0') {
        return text;
    }
    return std::to_wstring(code);
}

void wifi_watch(HWND window, UINT message) {
    static HANDLE handle = nullptr; // kept open on purpose: the events stop when it closes
    DWORD version = 0;
    if (handle != nullptr || !api_present() || WlanOpenHandle(2, nullptr, &version, &handle) != ERROR_SUCCESS) {
        return;
    }
    g_watcher = window;
    g_message = message;
    WlanRegisterNotification(handle, WLAN_NOTIFICATION_SOURCE_ACM, TRUE, on_event, nullptr, nullptr, nullptr);
}

} // namespace wincpp::settings
