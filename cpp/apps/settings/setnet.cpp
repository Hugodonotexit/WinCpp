#include "setnet.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <string>

#include <wincpp/utf16.h>

namespace wincpp::settings {

namespace {

bool has_control_or_space(std::wstring_view text) noexcept {
    return std::any_of(text.begin(), text.end(), [](wchar_t c) { return c <= L' ' || c == 0x7F; });
}

} // namespace

bool valid_proxy(std::wstring_view text) noexcept {
    return text.size() <= 200 && !has_control_or_space(text) && text.find_first_of(L"\"<>") == std::wstring_view::npos;
}

bool valid_proxy_script(std::wstring_view text) noexcept {
    if (text.empty()) {
        return true;
    }
    if (text.size() > 400 || has_control_or_space(text)) {
        return false;
    }
    std::wstring start(text.substr(0, 8));
    for (wchar_t& c : start) {
        c = c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c + 32) : c;
    }
    return start.starts_with(L"http://") || start.starts_with(L"https://") || start.starts_with(L"file://");
}

bool valid_hotspot_name(std::wstring_view text) noexcept {
    const bool blank = std::all_of(text.begin(), text.end(), [](wchar_t c) { return c == L' '; });
    return !blank && to_utf8(text).size() <= 32;
}

bool valid_hotspot_password(std::wstring_view text) noexcept {
    return text.size() >= 8 && text.size() <= 63 && std::all_of(text.begin(), text.end(), [](wchar_t c) { return c >= 0x20 && c < 0x7F; });
}

std::uint32_t night_step(std::string_view stored) noexcept {
    std::uint32_t kelvin = 0;
    const auto read = std::from_chars(stored.data(), stored.data() + stored.size(), kelvin);
    if (read.ec != std::errc() || read.ptr != stored.data() + stored.size()) {
        return 0;
    }
    return std::find(std::begin(kNightSteps), std::end(kNightSteps), kelvin) != std::end(kNightSteps) ? kelvin : 0;
}

std::array<float, 3> night_gains(std::uint32_t kelvin) noexcept {
    const float t = static_cast<float>(std::clamp<std::uint32_t>(kelvin, 1000, 6500)) / 100.0F;
    const float red = t <= 66.0F ? 255.0F : 329.69873F * std::pow(t - 60.0F, -0.13320476F);
    const float green = t <= 66.0F ? 99.4708F * std::log(t) - 161.11957F : 288.12217F * std::pow(t - 60.0F, -0.07551485F);
    const float blue = t >= 66.0F ? 255.0F : t <= 19.0F ? 0.0F : 138.51773F * std::log(t - 10.0F) - 305.0448F;
    return {std::clamp(red / 255.0F, 0.0F, 1.0F), std::clamp(green / 255.0F, 0.0F, 1.0F), std::clamp(blue / 255.0F, 0.0F, 1.0F)};
}

Ramp night_ramp(std::uint32_t kelvin) noexcept {
    const std::array<float, 3> gains = kelvin == 0 ? std::array<float, 3>{1.0F, 1.0F, 1.0F} : night_gains(kelvin);
    Ramp ramp{};
    for (std::size_t colour = 0; colour < 3; ++colour) {
        for (std::size_t i = 0; i < 256; ++i) {
            ramp[colour][i] = static_cast<std::uint16_t>(std::lround(static_cast<float>(i) * 257.0F * gains[colour]));
        }
    }
    return ramp;
}

} // namespace wincpp::settings
