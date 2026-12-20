#include "devrules.h"

#include <wincpp/utf16.h>

namespace wincpp::devices {

bool is_protected(std::wstring_view device_class) noexcept {
    static constexpr std::wstring_view kProtected[] = {L"system", L"computer", L"diskdrive", L"display", L"keyboard", L"mouse", L"hidclass", L"hdc",
        L"scsiadapter", L"volume", L"processor"};
    for (const std::wstring_view name : kProtected) {
        if (iequals(name, device_class)) {
            return true;
        }
    }
    return false;
}

std::wstring label(std::wstring_view name, bool absent, unsigned long problem, std::wstring_view absent_text) {
    if (absent) {
        return std::wstring(name) + L" (" + std::wstring(absent_text) + L")";
    }
    return problem == 0 ? std::wstring(name) : L"\u26A0 " + std::wstring(name);
}

} // namespace wincpp::devices
