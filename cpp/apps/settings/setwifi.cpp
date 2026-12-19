#include "setwifi.h"

#include <algorithm>
#include <cwchar>

namespace wincpp::settings {

namespace {

bool is_hex(std::wstring_view key, std::size_t length) noexcept {
    return key.size() == length && std::all_of(key.begin(), key.end(), [](wchar_t c) { return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F'); });
}

bool printable_ascii(std::wstring_view key) noexcept {
    return std::all_of(key.begin(), key.end(), [](wchar_t c) { return c >= 32 && c <= 126; });
}

} // namespace

std::optional<Security> security_of(bool secured, int auth, int cipher) noexcept {
    const bool tkip = cipher == dot11::kCipherTkip;
    const bool wep = cipher == dot11::kCipherWep || cipher == dot11::kCipherWep40 || cipher == dot11::kCipherWep104;
    switch (auth) {
    case dot11::kAuthOpen:
        if (!secured) {
            return Security{SecurityKind::open};
        }
        return wep ? std::optional<Security>(Security{SecurityKind::wep}) : std::nullopt;
    case dot11::kAuthSharedKey: return Security{SecurityKind::wep, true};
    case dot11::kAuthOwe: return Security{SecurityKind::owe};
    case dot11::kAuthWpaPsk: return Security{SecurityKind::wpa, false, tkip};
    case dot11::kAuthRsnaPsk: return Security{SecurityKind::wpa2, false, tkip};
    case dot11::kAuthWpa3Sae: return Security{SecurityKind::wpa3};
    default: return std::nullopt;
    }
}

bool needs_key(Security security) noexcept {
    return security.kind != SecurityKind::open && security.kind != SecurityKind::owe;
}

KeyCheck check_key(Security security, std::wstring_view key) noexcept {
    if (!needs_key(security)) {
        return KeyCheck::none;
    }
    if (security.kind == SecurityKind::wep) {
        const bool text = (key.size() == 5 || key.size() == 13) && printable_ascii(key);
        return text || is_hex(key, 10) || is_hex(key, 26) ? KeyCheck::network_key : KeyCheck::bad_wep;
    }
    if (security.kind != SecurityKind::wpa3 && is_hex(key, 64)) {
        return KeyCheck::network_key;
    }
    return key.size() >= 8 && key.size() <= 63 && printable_ascii(key) ? KeyCheck::pass_phrase : KeyCheck::bad_password;
}

std::wstring xml_escape(std::wstring_view text) {
    std::wstring out;
    for (const wchar_t c : text) {
        switch (c) {
        case L'&': out += L"&amp;"; break;
        case L'<': out += L"&lt;"; break;
        case L'>': out += L"&gt;"; break;
        case L'"': out += L"&quot;"; break;
        case L'\'': out += L"&apos;"; break;
        default:
            if (c >= 32 || c == L'\t') { // other control characters cannot stand in XML 1.0 at all
                out += c;
            }
        }
    }
    return out;
}

std::wstring profile_xml(std::wstring_view name, const std::vector<std::uint8_t>& ssid, Security security, std::wstring_view key, KeyCheck key_kind) {
    std::wstring hex;
    for (const std::uint8_t byte : ssid) {
        wchar_t part[4] = {};
        swprintf_s(part, L"%02X", byte);
        hex += part;
    }
    const wchar_t* auth = L"open";
    const wchar_t* cipher = security.tkip ? L"TKIP" : L"AES";
    switch (security.kind) {
    case SecurityKind::open: cipher = L"none"; break;
    case SecurityKind::owe: auth = L"OWE"; cipher = L"AES"; break;
    case SecurityKind::wep: auth = security.shared ? L"shared" : L"open"; cipher = L"WEP"; break;
    case SecurityKind::wpa: auth = L"WPAPSK"; break;
    case SecurityKind::wpa2: auth = L"WPA2PSK"; break;
    case SecurityKind::wpa3: auth = L"WPA3SAE"; cipher = L"AES"; break;
    }
    std::wstring shared;
    if (needs_key(security)) {
        shared = std::wstring(L"<sharedKey><keyType>") + (key_kind == KeyCheck::network_key ? L"networkKey" : L"passPhrase") + L"</keyType><protected>false</protected><keyMaterial>"
            + xml_escape(key) + L"</keyMaterial></sharedKey>" + (security.kind == SecurityKind::wep ? L"<keyIndex>0</keyIndex>" : L"");
    }
    const std::wstring safe = xml_escape(name);
    return L"<?xml version=\"1.0\"?><WLANProfile xmlns=\"http://www.microsoft.com/networking/WLAN/profile/v1\"><name>" + safe + L"</name><SSIDConfig><SSID><hex>" + hex + L"</hex><name>" + safe
        + L"</name></SSID></SSIDConfig><connectionType>ESS</connectionType><connectionMode>auto</connectionMode><MSM><security><authEncryption><authentication>" + auth
        + L"</authentication><encryption>" + cipher + L"</encryption><useOneX>false</useOneX></authEncryption>" + shared + L"</security></MSM></WLANProfile>";
}

std::vector<Network> tidy(std::vector<Network> networks) {
    std::vector<Network> out;
    for (Network& n : networks) {
        if (n.ssid.empty()) {
            continue;
        }
        const auto same = std::find_if(out.begin(), out.end(), [&n](const Network& o) { return o.ssid == n.ssid; });
        if (same == out.end()) {
            out.push_back(std::move(n));
            continue;
        }
        if (n.connected || (!same->connected && n.quality > same->quality)) {
            same->adapter = n.adapter; // the adapter that is connected, else the one with the better signal
        }
        same->quality = std::max(same->quality, n.quality);
        same->connected = same->connected || n.connected;
        if (!same->profile) {
            same->profile = std::move(n.profile);
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const Network& a, const Network& b) { return a.connected != b.connected ? a.connected : a.quality > b.quality; });
    return out;
}

} // namespace wincpp::settings
