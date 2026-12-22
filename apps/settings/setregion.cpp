#include "setregion.h"

#include <algorithm>

namespace wincpp::settings {

namespace {

constexpr std::pair<ClockJob, std::wstring_view> kJobs[] = {{ClockJob::auto_on, L"auto-on"}, {ClockJob::auto_off, L"auto-off"}, {ClockJob::zone_on, L"zone-on"},
    {ClockJob::zone_off, L"zone-off"}, {ClockJob::sync, L"sync"}};

bool is_hex(wchar_t c) noexcept {
    return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
}

bool is_word(wchar_t c) noexcept {
    return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
}

/// "{8-4-4-4-12}" in hexadecimal digits.
bool is_guid(std::wstring_view text) noexcept {
    if (text.size() != 38 || text.front() != L'{' || text.back() != L'}') {
        return false;
    }
    for (std::size_t i = 1; i < 37; ++i) {
        const bool dash = i == 9 || i == 14 || i == 19 || i == 24;
        if (dash ? text[i] != L'-' : !is_hex(text[i])) {
            return false;
        }
    }
    return true;
}

std::wstring guarded(const std::wstring& body) {
    return L"$ErrorActionPreference='Stop'; $WarningPreference='SilentlyContinue'; try { " + body + L" } catch { exit 1 }; exit 0";
}

} // namespace

std::wstring_view clock_job_name(ClockJob job) noexcept {
    for (const auto& [known, name] : kJobs) {
        if (known == job) {
            return name;
        }
    }
    return {};
}

std::optional<ClockJob> clock_job_from(std::wstring_view arguments) {
    constexpr std::wstring_view kOption = L"--clock ";
    if (!arguments.starts_with(kOption)) {
        return std::nullopt;
    }
    arguments.remove_prefix(kOption.size());
    for (const auto& [job, name] : kJobs) {
        if (name == arguments) {
            return job;
        }
    }
    return std::nullopt;
}

bool clock_is_automatic(std::wstring_view type) noexcept {
    // NTP (a server on the internet), NT5DS (the domain), AllSync (both); NoSync is off
    constexpr std::wstring_view kOff = L"nosync";
    return !type.empty() && !(type.size() == kOff.size() && std::equal(type.begin(), type.end(), kOff.begin(), [](wchar_t a, wchar_t b) { return (a >= L'A' && a <= L'Z' ? a + 32 : a) == b; }));
}

bool valid_tag(std::wstring_view tag) noexcept {
    return tag.size() >= 2 && tag.size() <= 80 && is_word(tag.front()) && is_word(tag.back()) && std::all_of(tag.begin(), tag.end(), [](wchar_t c) { return is_word(c) || c == L'-'; });
}

bool valid_keyboard(std::wstring_view keyboard) noexcept {
    if (keyboard.size() < 13 || keyboard[4] != L':' || !std::all_of(keyboard.begin(), keyboard.begin() + 4, is_hex)) {
        return false;
    }
    const std::wstring_view what = keyboard.substr(5);
    return what.size() == 8 ? std::all_of(what.begin(), what.end(), is_hex) : what.size() == 76 && is_guid(what.substr(0, 38)) && is_guid(what.substr(38));
}

std::wstring language_script(LanguageDeed deed, std::wstring_view tag, std::wstring_view keyboard) {
    const bool about_keyboard = deed == LanguageDeed::add_keyboard || deed == LanguageDeed::remove_keyboard;
    if (!valid_tag(tag) || (about_keyboard && !valid_keyboard(keyboard))) {
        return {};
    }
    const std::wstring name = L"'" + std::wstring(tag) + L"'", board = L"'" + std::wstring(keyboard) + L"'";
    std::wstring body = L"$l = Get-WinUserLanguageList; $x = @($l | Where-Object { $_.LanguageTag -eq " + name + L" })[0]; ";
    if (deed == LanguageDeed::add) {
        body += L"if ($x -eq $null) { $l.Add((New-WinUserLanguageList " + name + L")[0]) }; ";
    } else {
        body += L"if ($x -eq $null) { throw 'gone' }; ";
    }
    switch (deed) {
    case LanguageDeed::add: break;
    case LanguageDeed::remove: body += L"if ($l.Count -lt 2) { throw 'last' }; [void]$l.Remove($x); "; break;
    case LanguageDeed::up: body += L"$i = $l.IndexOf($x); if ($i -gt 0) { $l.RemoveAt($i); $l.Insert($i - 1, $x) }; "; break;
    case LanguageDeed::down: body += L"$i = $l.IndexOf($x); if ($i -lt $l.Count - 1) { $l.RemoveAt($i); $l.Insert($i + 1, $x) }; "; break;
    case LanguageDeed::add_keyboard: body += L"if (@($x.InputMethodTips) -notcontains " + board + L") { $x.InputMethodTips.Add(" + board + L") }; "; break;
    case LanguageDeed::remove_keyboard:
        body += L"$k = @($x.InputMethodTips | Where-Object { $_ -eq " + board + L" })[0]; if ($k -ne $null) { [void]$x.InputMethodTips.Remove($k) }; ";
        break;
    }
    return guarded(body + L"Set-WinUserLanguageList $l -Force");
}

std::wstring format_script(std::wstring_view tag) {
    return valid_tag(tag) ? guarded(L"Set-Culture -CultureInfo '" + std::wstring(tag) + L"'") : std::wstring();
}

std::wstring display_script(std::wstring_view tag) {
    return valid_tag(tag) ? guarded(L"Set-WinUILanguageOverride -Language '" + std::wstring(tag) + L"'") : std::wstring();
}

} // namespace wincpp::settings
