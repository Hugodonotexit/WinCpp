// The Wi-Fi page without Windows: what a network's announced security needs, checking a typed key, the profile
// document Windows stores for a new network, and the list as it is shown.
#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wincpp::settings {

// Windows' numbers for authentication and cipher (DOT11_AUTH_ALGORITHM, DOT11_CIPHER_ALGORITHM); wifi.cpp checks
// them against the SDK's.
namespace dot11 {
inline constexpr int kAuthOpen = 1, kAuthSharedKey = 2, kAuthWpa = 3, kAuthWpaPsk = 4, kAuthRsna = 6, kAuthRsnaPsk = 7, kAuthWpa3Sae = 9, kAuthOwe = 10;
inline constexpr int kCipherNone = 0, kCipherWep40 = 1, kCipherTkip = 2, kCipherCcmp = 4, kCipherWep104 = 5, kCipherWep = 0x101;
} // namespace dot11

enum class SecurityKind { open, owe, wep, wpa, wpa2, wpa3 };
struct Security {
    SecurityKind kind = SecurityKind::open;
    bool shared = false; // WEP with shared-key authentication
    bool tkip = false;   // WPA/WPA2 with the old cipher
    bool operator==(const Security&) const = default;
};
/// What a profile for the network needs. Nothing: 802.1X (a company network with a sign-in) or something unknown;
/// such a network is joined here only when Windows already has a profile for it.
std::optional<Security> security_of(bool secured, int auth, int cipher) noexcept;
/// Open and "enhanced open" networks have no key.
bool needs_key(Security security) noexcept;

enum class KeyCheck { none, pass_phrase, network_key, bad_wep, bad_password };
/// How the profile names the key, or why the key cannot be right; checked before Windows sees it.
KeyCheck check_key(Security security, std::wstring_view key) noexcept;

/// For text inside an XML document.
std::wstring xml_escape(std::wstring_view text);
/// The profile (schema v1) of one network. The name goes in as hex too, so any bytes are matched exactly; every
/// text is escaped, so a name or password with `<` or `&` cannot change the document.
std::wstring profile_xml(std::wstring_view name, const std::vector<std::uint8_t>& ssid, Security security, std::wstring_view key, KeyCheck key_kind);

struct Network {
    std::wstring name;
    std::vector<std::uint8_t> ssid;          // the name's bytes: they need not be text
    unsigned quality = 0;                    // 0..100
    bool connected = false;
    std::optional<std::wstring> profile;     // a saved profile: these connect with one click
    std::optional<Security> security;
    std::array<std::uint8_t, 16> adapter = {}; // the adapter that sees it
};
/// One entry per name: Windows lists a saved network twice (with and without its profile), and each adapter lists
/// it again. Merged are the strongest signal, the profile and the connected flag; the connected one comes first,
/// then by signal. Networks without a name are dropped.
std::vector<Network> tidy(std::vector<Network> networks);

} // namespace wincpp::settings
