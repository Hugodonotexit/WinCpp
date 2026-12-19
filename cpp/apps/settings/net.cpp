#include "net.h"

#include <algorithm>
#include <cstring>

#include <winsock2.h> // before windows.h

#include <windows.h>

#include <ws2tcpip.h> // before iphlpapi.h: it brings the types GetIfEntry2 is declared with

#include <iphlpapi.h>
#include <netlistmgr.h>

#include <wil/com.h>

#include <wincpp/utf16.h>

namespace wincpp::settings {

namespace {

/// An address as text; with `v4` the bytes of an IPv4 address are given too. Empty for another family.
std::wstring address_text(const SOCKET_ADDRESS& address, Ipv4* v4 = nullptr, bool* is_v6_link_local = nullptr) {
    wchar_t text[INET6_ADDRSTRLEN] = {};
    if (address.lpSockaddr == nullptr) {
        return {};
    }
    if (address.lpSockaddr->sa_family == AF_INET && address.iSockaddrLength >= static_cast<int>(sizeof(sockaddr_in))) {
        const auto* in = reinterpret_cast<const sockaddr_in*>(address.lpSockaddr);
        if (v4 != nullptr) {
            std::memcpy(v4->address.data(), &in->sin_addr, 4);
        }
        return InetNtopW(AF_INET, &in->sin_addr, text, std::size(text)) != nullptr ? text : L"";
    }
    if (address.lpSockaddr->sa_family == AF_INET6 && address.iSockaddrLength >= static_cast<int>(sizeof(sockaddr_in6))) {
        const auto* in = reinterpret_cast<const sockaddr_in6*>(address.lpSockaddr);
        if (is_v6_link_local != nullptr) {
            *is_v6_link_local = in->sin6_addr.u.Byte[0] == 0xFE && (in->sin6_addr.u.Byte[1] & 0xC0) == 0x80;
        }
        return InetNtopW(AF_INET6, &in->sin6_addr, text, std::size(text)) != nullptr ? text : L"";
    }
    return {};
}

void add_once(std::vector<std::wstring>& to, std::wstring value) {
    if (!value.empty() && std::find(to.begin(), to.end(), value) == to.end()) {
        to.push_back(std::move(value)); // Windows lists a router's IPv6 DNS once per prefix
    }
}

/// Internet per adapter, as the Network List Manager (the source of Windows' own tray icon) reports it.
std::vector<std::pair<GUID, bool>> internet() {
    std::vector<std::pair<GUID, bool>> out;
    wil::com_ptr_nothrow<INetworkListManager> manager;
    wil::com_ptr_nothrow<IEnumNetworkConnections> connections;
    if (FAILED(CoCreateInstance(CLSID_NetworkListManager, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&manager))) || FAILED(manager->GetNetworkConnections(&connections))) {
        return out;
    }
    for (int guard = 0; guard < 256; ++guard) {
        wil::com_ptr_nothrow<INetworkConnection> one;
        ULONG fetched = 0;
        if (connections->Next(1, &one, &fetched) != S_OK || fetched == 0 || !one) {
            break;
        }
        GUID id = {};
        NLM_CONNECTIVITY connectivity = NLM_CONNECTIVITY_DISCONNECTED;
        if (SUCCEEDED(one->GetAdapterId(&id)) && SUCCEEDED(one->GetConnectivity(&connectivity))) {
            out.emplace_back(id, (connectivity & (NLM_CONNECTIVITY_IPV4_INTERNET | NLM_CONNECTIVITY_IPV6_INTERNET)) != 0);
        }
    }
    return out;
}

} // namespace

std::vector<Adapter> adapters() {
    std::vector<Adapter> out;
    ULONG size = 16 * 1024;
    std::vector<std::uint64_t> buffer; // 8-byte words: the structures need that alignment
    ULONG code = ERROR_BUFFER_OVERFLOW;
    for (int attempt = 0; attempt < 3 && code == ERROR_BUFFER_OVERFLOW; ++attempt) {
        buffer.assign(size / 8 + 1, 0);
        code = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_INCLUDE_GATEWAYS, nullptr,
            reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
    }
    if (code != ERROR_SUCCESS) {
        return out;
    }
    const auto online = internet();
    for (const IP_ADAPTER_ADDRESSES* a = reinterpret_cast<const IP_ADAPTER_ADDRESSES*>(buffer.data()); a != nullptr; a = a->Next) {
        if (a->IfType != IF_TYPE_ETHERNET_CSMACD && a->IfType != IF_TYPE_IEEE80211) {
            continue;
        }
        MIB_IF_ROW2 row = {};
        row.InterfaceLuid = a->Luid;
        if (GetIfEntry2(&row) != NO_ERROR || !row.InterfaceAndOperStatusFlags.HardwareInterface) {
            continue;
        }
        Adapter adapter;
        adapter.name = a->FriendlyName != nullptr ? a->FriendlyName : L"";
        adapter.description = a->Description != nullptr ? a->Description : L"";
        adapter.wifi = a->IfType == IF_TYPE_IEEE80211;
        adapter.up = a->OperStatus == IfOperStatusUp;
        adapter.dhcp = (a->Flags & IP_ADAPTER_DHCP_ENABLED) != 0;
        adapter.bits_per_second = a->TransmitLinkSpeed == ~0ULL ? 0 : a->TransmitLinkSpeed;
        adapter.received = row.InOctets;
        adapter.sent = row.OutOctets;
        adapter.mac = mac_text({a->PhysicalAddress, std::min<std::size_t>(a->PhysicalAddressLength, std::size(a->PhysicalAddress))});
        for (const auto* u = a->FirstUnicastAddress; u != nullptr; u = u->Next) {
            Ipv4 v4;
            bool link_local_v6 = false;
            const std::wstring text = address_text(u->Address, &v4, &link_local_v6);
            if (u->Address.lpSockaddr != nullptr && u->Address.lpSockaddr->sa_family == AF_INET) {
                v4.prefix = u->OnLinkPrefixLength;
                adapter.ipv4.push_back(v4);
            } else if (!link_local_v6) {
                add_once(adapter.ipv6, text);
            }
        }
        for (const auto* g = a->FirstGatewayAddress; g != nullptr; g = g->Next) {
            add_once(adapter.gateways, address_text(g->Address));
        }
        for (const auto* d = a->FirstDnsServerAddress; d != nullptr; d = d->Next) {
            add_once(adapter.dns, address_text(d->Address));
        }
        GUID id = {};
        if (a->AdapterName != nullptr && SUCCEEDED(CLSIDFromString(to_wide(a->AdapterName).c_str(), &id))) {
            for (const auto& [known, has_internet] : online) {
                if (IsEqualGUID(known, id)) {
                    adapter.internet = has_internet;
                }
            }
        }
        out.push_back(std::move(adapter));
    }
    std::stable_sort(out.begin(), out.end(), [](const Adapter& a, const Adapter& b) { return a.up && !b.up; });
    return out;
}

} // namespace wincpp::settings
