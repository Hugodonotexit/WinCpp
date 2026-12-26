#include "people.h"

#include <algorithm>
#include <cwchar>

#include <windows.h>

#include <initguid.h> // before devpkey.h: the names of the properties are defined here

#include <devpkey.h>
#include <lm.h>
#include <setupapi.h>
#include <shlwapi.h>
#include <winspool.h>

#include <wil/resource.h>

#include <wincpp/utf16.h>

namespace wincpp::settings {

namespace {

using DeviceList = wil::unique_any_handle_invalid<decltype(\&SetupDiDestroyDeviceInfoList), SetupDiDestroyDeviceInfoList>;

} // namespace

std::vector<Person> people() {
    std::vector<Person> out;
    wchar_t self[256] = {};
    DWORD length = 256;
    (void)GetUserNameW(self, &length);
    DWORD resume = 0;
    for (NET_API_STATUS status = ERROR_MORE_DATA; status == ERROR_MORE_DATA;) {
        USER_INFO_2* list = nullptr;
        DWORD count = 0, total = 0;
        status = NetUserEnum(nullptr, 2, FILTER_NORMAL_ACCOUNT, reinterpret_cast<BYTE**>(&list), MAX_PREFERRED_LENGTH, &count, &total, &resume);
        if (status != NERR_Success && status != ERROR_MORE_DATA) {
            break;
        }
        for (DWORD i = 0; i < count; ++i) {
            const USER_INFO_2& one = list[i];
            const bool off = (one.usri2_flags & UF_ACCOUNTDISABLE) != 0;
            if (off && (StrStrIW(one.usri2_name, L"Guest") != nullptr || StrStrIW(one.usri2_name, L"WDAG") != nullptr || StrStrIW(one.usri2_name, L"DefaultAccount") != nullptr || one.usri2_priv == USER_PRIV_ADMIN)) {
                continue;
            }
            out.push_back({one.usri2_name, one.usri2_full_name != nullptr ? one.usri2_full_name : L"", one.usri2_priv == USER_PRIV_ADMIN, off, iequals(one.usri2_name, self)});
        }
        if (list != nullptr) {
            NetApiBufferFree(list);
        }
    }
    std::sort(out.begin(), out.end(), [](const Person& a, const Person& b) { return a.self != b.self ? a.self : StrCmpLogicalW(a.login.c_str(), b.login.c_str()) < 0; });
    return out;
}

std::wstring microsoft_account() {
    wil::unique_hkey key;
    wchar_t name[320] = {};
    DWORD length = 320;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\IdentityCRL\\UserExtendedProperties", 0, KEY_READ, &key) != ERROR_SUCCESS ||
        RegEnumKeyExW(key.get(), 0, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) {
        return {};
    }
    return name;
}

std::vector<Printer> printers() {
    std::vector<Printer> out;
    DWORD bytes = 0, count = 0;
    constexpr DWORD kWhich = PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS;
    EnumPrintersW(kWhich, nullptr, 4, nullptr, 0, &bytes, &count);
    if (bytes == 0) {
        return out;
    }
    std::vector<BYTE> data(bytes);
    if (!EnumPrintersW(kWhich, nullptr, 4, data.data(), bytes, &bytes, &count)) {
        return out;
    }
    wchar_t chosen[512] = {};
    DWORD length = 512;
    if (!GetDefaultPrinterW(chosen, &length)) {
        chosen[0] = L'\0';
    }
    const auto* list = reinterpret_cast<const PRINTER_INFO_4W*>(data.data());
    for (DWORD i = 0; i < count; ++i) {
        out.push_back({list[i].pPrinterName, iequals(list[i].pPrinterName, chosen)});
    }
    std::sort(out.begin(), out.end(), [](const Printer& a, const Printer& b) { return StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0; });
    return out;
}

unsigned long choose_printer(const std::wstring& name) {
    return SetDefaultPrinterW(name.c_str()) ? ERROR_SUCCESS : GetLastError();
}

std::vector<Plugged> plugged_in() {
    std::vector<Plugged> out;
    const DeviceList all(SetupDiGetClassDevsW(nullptr, L"USB", nullptr, DIGCF_ALLCLASSES | DIGCF_PRESENT));
    if (!all) {
        return out;
    }
    SP_DEVINFO_DATA device = {sizeof(device)};
    for (DWORD i = 0; SetupDiEnumDeviceInfo(all.get(), i, &device); ++i) {
        wchar_t id[512] = {}, name[256] = {}, service[64] = {}, kind[256] = {};
        DEVPROPTYPE type = 0;
        if (!SetupDiGetDeviceInstanceIdW(all.get(), &device, id, 512, nullptr) || StrStrIW(id, L"&MI_") != nullptr || StrStrIW(id, L"ROOT_HUB") != nullptr) {
            continue; // a part of a device, or the port itself
        }
        (void)SetupDiGetDeviceRegistryPropertyW(all.get(), &device, SPDRP_SERVICE, nullptr, reinterpret_cast<BYTE*>(service), sizeof(service) - sizeof(wchar_t), nullptr);
        if (StrStrIW(service, L"hub") != nullptr || !SetupDiGetDevicePropertyW(all.get(), &device, &DEVPKEY_Device_BusReportedDeviceDesc, &type, reinterpret_cast<BYTE*>(name), sizeof(name) - sizeof(wchar_t), nullptr, 0) ||
            name[0] == L'\0') {
            continue;
        }
        if (!iequals(service, L"usbccgp")) { // a device of several parts has no kind of its own
            (void)SetupDiGetClassDescriptionW(&device.ClassGuid, kind, 256, nullptr);
        }
        if (std::none_of(out.begin(), out.end(), [&name](const Plugged& known) { return known.name == name; })) {
            out.push_back({name, kind});
        }
    }
    std::sort(out.begin(), out.end(), [](const Plugged& a, const Plugged& b) { return StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0; });
    return out;
}

} // namespace wincpp::settings
