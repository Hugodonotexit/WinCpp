#include "region.h"

#include <algorithm>
#include <cwchar>
#include <iterator>

#include <windows.h>

#include <shellapi.h>
#include <shlwapi.h>

#include <wil/resource.h>

#include <wincpp/processes.h>
#include <wincpp/registry.h>
#include <wincpp/services.h>
#include <wincpp/utf16.h>

namespace wincpp::settings {

namespace {

constexpr wchar_t kTimeService[] = L"w32time", kZoneService[] = L"tzautoupdate";
constexpr wchar_t kTimeKey[] = LR"(HKLM\SYSTEM\CurrentControlSet\Services\W32Time\Parameters)";
constexpr wchar_t kZones[] = LR"(HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Time Zones)";
constexpr wchar_t kLanguages[] = LR"(HKCU\Control Panel\International\User Profile)";
constexpr wchar_t kLayouts[] = LR"(HKLM\SYSTEM\CurrentControlSet\Control\Keyboard Layouts)";
constexpr wchar_t kMethods[] = LR"(HKLM\SOFTWARE\Microsoft\CTF\TIP)";

std::wstring read_text(const std::wstring& key, std::wstring_view name) {
    const auto value = reg_read(key, name);
    return value && value.value() ? reg_as_string(*value.value()).value_or(std::wstring()) : std::wstring();
}

/// A text the registry keeps as "@file.dll,-number"; empty when Windows has none.
std::wstring from_file(const std::wstring& text) {
    wchar_t shown[256] = {};
    return !text.empty() && SUCCEEDED(SHLoadIndirectString(text.c_str(), shown, 256, nullptr)) ? std::wstring(shown) : std::wstring();
}

std::wstring locale_info(const wchar_t* locale, LCTYPE what) {
    wchar_t text[256] = {};
    return GetLocaleInfoEx(locale, what, text, 256) > 0 ? std::wstring(text) : std::wstring();
}

/// Tells every window, as Windows' own Settings does: clocks and calendars write in the new way at once.
void tell_all(const wchar_t* what) {
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(what), SMTO_ABORTIFHUNG, 200, nullptr);
}

void by_name(std::vector<Named>& items) {
    std::sort(items.begin(), items.end(), [](const Named& a, const Named& b) {
        return CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE, a.name.c_str(), -1, b.name.c_str(), -1, nullptr, nullptr, 0) == CSTR_LESS_THAN;
    });
}

std::wstring zone_name(const std::wstring& id) {
    const std::wstring key = std::wstring(kZones) + L'\\' + id;
    std::wstring name = from_file(read_text(key, L"MUI_Display"));
    return !name.empty() ? name : read_text(key, L"Display");
}

/// The zone as Windows' list has it, for setting it.
std::optional<DYNAMIC_TIME_ZONE_INFORMATION> zone_of(const std::wstring& id) {
    DYNAMIC_TIME_ZONE_INFORMATION zone = {};
    for (DWORD i = 0; EnumDynamicTimeZoneInformation(i, &zone) == ERROR_SUCCESS; ++i) {
        if (id == zone.TimeZoneKeyName) {
            return zone;
        }
    }
    return std::nullopt;
}

/// Every user has the right to change the time zone, but it lies unused until it is switched on.
void allow_zone_change() {
    wil::unique_handle token;
    TOKEN_PRIVILEGES want = {};
    want.PrivilegeCount = 1;
    want.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token) && LookupPrivilegeValueW(nullptr, SE_TIME_ZONE_NAME, &want.Privileges[0].Luid)) {
        AdjustTokenPrivileges(token.get(), FALSE, &want, 0, nullptr, nullptr); // when it fails, setting the zone says so
    }
}

std::filesystem::path system_file(const wchar_t* name) {
    wchar_t folder[MAX_PATH] = {};
    const UINT n = GetSystemDirectoryW(folder, MAX_PATH);
    return n > 0 && n < MAX_PATH ? std::filesystem::path(folder) / name : std::filesystem::path();
}

unsigned long start_service(const wchar_t* name) {
    const wil::unique_schandle manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
    const wil::unique_schandle service(manager ? OpenServiceW(manager.get(), name, SERVICE_START | SERVICE_QUERY_STATUS) : nullptr);
    if (!service) {
        return GetLastError();
    }
    if (!StartServiceW(service.get(), 0, nullptr)) {
        const DWORD code = GetLastError();
        return code == ERROR_SERVICE_ALREADY_RUNNING ? ERROR_SUCCESS : code;
    }
    SERVICE_STATUS status = {};
    for (int i = 0; i < 50 && QueryServiceStatus(service.get(), &status) && status.dwCurrentState == SERVICE_START_PENDING; ++i) {
        Sleep(100);
    }
    return ERROR_SUCCESS;
}

std::wstring keyboard_name(const std::wstring& id) {
    if (!valid_keyboard(id)) {
        return id;
    }
    const std::wstring what = id.substr(5);
    const bool method = what.front() == L'{';
    const std::wstring key = method ? std::wstring(kMethods) + L'\\' + what.substr(0, 38) + L"\\LanguageProfile\\0x0000" + id.substr(0, 4) + L'\\' + what.substr(38) : std::wstring(kLayouts) + L'\\' + what;
    std::wstring name = from_file(read_text(key, method ? L"Display Description" : L"Layout Display Name"));
    if (name.empty()) {
        name = read_text(key, method ? L"Description" : L"Layout Text");
    }
    return name.empty() ? id : name;
}

/// The number Windows' keyboards know a language by, as four digits; empty for one that has none.
std::wstring language_number(const UserLanguage& language) {
    if (!language.keyboards.empty()) {
        return language.keyboards.front().id.substr(0, 4);
    }
    wchar_t locale[LOCALE_NAME_MAX_LENGTH] = {}, number[8] = {};
    LCID id = LocaleNameToLCID(language.tag.c_str(), 0);
    if ((id == 0 || LANGIDFROMLCID(id) == LOCALE_CUSTOM_UNSPECIFIED) && ResolveLocaleName(language.tag.c_str(), locale, LOCALE_NAME_MAX_LENGTH) > 0) {
        id = LocaleNameToLCID(locale, 0);
    }
    if (id == 0 || LANGIDFROMLCID(id) == LOCALE_CUSTOM_UNSPECIFIED) {
        return {};
    }
    swprintf_s(number, L"%04X", static_cast<unsigned>(LANGIDFROMLCID(id)));
    return number;
}

BOOL CALLBACK take_text(wchar_t* text, LPARAM to) {
    reinterpret_cast<std::vector<std::wstring>*>(to)->emplace_back(text);
    return TRUE;
}
BOOL CALLBACK take_date(wchar_t* text, CALID, LPARAM to) {
    return take_text(text, to);
}
BOOL CALLBACK take_locale(wchar_t* text, DWORD, LPARAM to) {
    return take_text(text, to);
}

LCTYPE type_of(Pattern which) noexcept {
    switch (which) {
    case Pattern::short_date: return LOCALE_SSHORTDATE;
    case Pattern::long_date: return LOCALE_SLONGDATE;
    case Pattern::short_time: return LOCALE_SSHORTTIME;
    case Pattern::long_time: break;
    }
    return LOCALE_STIMEFORMAT;
}

unsigned long set_format(LCTYPE what, const std::wstring& value) {
    if (!SetLocaleInfoW(LOCALE_USER_DEFAULT, what, value.c_str())) {
        return GetLastError();
    }
    tell_all(L"intl");
    return ERROR_SUCCESS;
}

} // namespace

// ---- the clock ----

std::wstring clock_text() {
    return pattern_text(Pattern::long_date, pattern_now(Pattern::long_date)) + L"  " + pattern_text(Pattern::long_time, pattern_now(Pattern::long_time));
}

bool clock_automatic() {
    const auto mode = service_start_mode(kTimeService);
    return clock_is_automatic(read_text(kTimeKey, L"Type")) && mode && mode.value() && *mode.value() != StartMode::disabled;
}

std::optional<bool> zone_automatic() {
    const auto mode = service_start_mode(kZoneService);
    return mode && mode.value() ? std::optional<bool>(*mode.value() != StartMode::disabled) : std::nullopt;
}

unsigned long run_clock_job(ClockJob job) {
    if (is_elevated()) {
        return static_cast<unsigned long>(clock_job(job));
    }
    wchar_t self[MAX_PATH] = {};
    if (const DWORD n = GetModuleFileNameW(nullptr, self, MAX_PATH); n == 0 || n >= MAX_PATH) {
        return ERROR_FILE_NOT_FOUND;
    }
    const std::wstring arguments = L"--clock " + std::wstring(clock_job_name(job));
    SHELLEXECUTEINFOW start = {};
    start.cbSize = sizeof(start);
    start.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    start.lpVerb = L"runas";
    start.lpFile = self;
    start.lpParameters = arguments.c_str();
    start.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&start)) {
        return GetLastError();
    }
    const wil::unique_handle process(start.hProcess);
    DWORD code = ERROR_GEN_FAILURE;
    if (!process || WaitForSingleObject(process.get(), INFINITE) != WAIT_OBJECT_0 || !GetExitCodeProcess(process.get(), &code)) {
        return GetLastError();
    }
    return code;
}

int clock_job(ClockJob job) {
    const auto time_tool = [](const wchar_t* arguments) {
        const auto run = run_and_wait(system_file(L"w32tm.exe"), arguments);
        return run ? static_cast<int>(run.value()) : ERROR_FILE_NOT_FOUND;
    };
    switch (job) {
    case ClockJob::auto_on: {
        // a member of a domain that was switched off here goes on with the servers of the Parameters key
        if (!clock_is_automatic(read_text(kTimeKey, L"Type")) && !reg_write(kTimeKey, L"Type", reg_sz(L"NTP"))) {
            return ERROR_ACCESS_DENIED;
        }
        if (const auto mode = service_start_mode(kTimeService); mode && mode.value() == StartMode::disabled && !set_service_start_mode(kTimeService, StartMode::demand)) {
            return ERROR_ACCESS_DENIED;
        }
        if (const unsigned long code = start_service(kTimeService); code != ERROR_SUCCESS) {
            return static_cast<int>(code);
        }
        (void)time_tool(L"/config /update");
        (void)time_tool(L"/resync /nowait"); // without a network it is set later by itself
        return 0;
    }
    case ClockJob::auto_off:
        if (!reg_write(kTimeKey, L"Type", reg_sz(L"NoSync"))) {
            return ERROR_ACCESS_DENIED;
        }
        (void)time_tool(L"/config /update"); // a service that does not run reads it when it starts
        return 0;
    case ClockJob::zone_on:
        if (!set_service_start_mode(kZoneService, StartMode::demand)) {
            return ERROR_ACCESS_DENIED;
        }
        (void)start_service(kZoneService); // else Windows starts it when the network changes
        return 0;
    case ClockJob::zone_off:
        if (!set_service_start_mode(kZoneService, StartMode::disabled)) {
            return ERROR_ACCESS_DENIED;
        }
        stop_service(kZoneService);
        return 0;
    case ClockJob::sync:
        if (const unsigned long code = start_service(kTimeService); code != ERROR_SUCCESS) {
            return static_cast<int>(code);
        }
        return time_tool(L"/resync");
    }
    return ERROR_INVALID_PARAMETER;
}

ZoneNow zone_now() {
    DYNAMIC_TIME_ZONE_INFORMATION zone = {};
    ZoneNow out;
    if (GetDynamicTimeZoneInformation(&zone) == TIME_ZONE_ID_INVALID) {
        return out;
    }
    out.id = zone.TimeZoneKeyName;
    out.name = zone_name(out.id);
    if (out.name.empty()) {
        out.name = zone.StandardName;
    }
    out.summer = zone.DynamicDaylightTimeDisabled == FALSE;
    // with summer time off Windows leaves the change dates out: the list has them
    const auto listed = zone_of(out.id);
    out.has_summer = zone.DaylightDate.wMonth != 0 || (listed && listed->DaylightDate.wMonth != 0);
    return out;
}

std::vector<Named> zones() {
    std::vector<std::pair<LONG, Named>> found;
    DYNAMIC_TIME_ZONE_INFORMATION zone = {};
    for (DWORD i = 0; EnumDynamicTimeZoneInformation(i, &zone) == ERROR_SUCCESS; ++i) {
        std::wstring name = zone_name(zone.TimeZoneKeyName);
        found.push_back({zone.Bias, {zone.TimeZoneKeyName, name.empty() ? std::wstring(zone.StandardName) : std::move(name)}});
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first > b.first : a.second.name < b.second.name; });
    std::vector<Named> out;
    for (auto& [bias, named] : found) {
        out.push_back(std::move(named));
    }
    return out;
}

unsigned long set_zone(const std::wstring& id, bool summer) {
    auto zone = zone_of(id);
    if (!zone) {
        return ERROR_NOT_FOUND;
    }
    zone->DynamicDaylightTimeDisabled = summer ? FALSE : TRUE;
    allow_zone_change();
    if (!SetDynamicTimeZoneInformation(&*zone)) {
        return GetLastError();
    }
    tell_all(nullptr);
    return ERROR_SUCCESS;
}

// ---- the region ----

std::wstring country_now() {
    wchar_t name[LOCALE_NAME_MAX_LENGTH] = {};
    return GetUserDefaultGeoName(name, LOCALE_NAME_MAX_LENGTH) > 0 ? std::wstring(name) : std::wstring();
}

std::wstring country_name(const std::wstring& id) {
    wchar_t name[256] = {};
    std::wstring of = id; // the call asks for a text it may write to
    return !id.empty() && GetGeoInfoEx(of.data(), GEO_FRIENDLYNAME, name, 256) > 0 ? std::wstring(name) : id;
}

std::vector<Named> countries() {
    std::vector<std::wstring> ids;
    EnumSystemGeoNames(GEOCLASS_NATION, take_text, reinterpret_cast<LPARAM>(&ids));
    std::vector<Named> out;
    for (std::wstring& id : ids) {
        if (std::wstring name = country_name(id); !name.empty() && name != id) {
            out.push_back({std::move(id), std::move(name)});
        }
    }
    by_name(out);
    return out;
}

unsigned long set_country(const std::wstring& id) {
    std::wstring to = id;
    return SetUserGeoName(to.data()) ? ERROR_SUCCESS : GetLastError();
}

std::wstring format_now() {
    wchar_t name[LOCALE_NAME_MAX_LENGTH] = {};
    return GetUserDefaultLocaleName(name, LOCALE_NAME_MAX_LENGTH) > 0 ? std::wstring(name) : std::wstring();
}

std::wstring language_name(const std::wstring& tag) {
    std::wstring name = locale_info(tag.c_str(), LOCALE_SLOCALIZEDDISPLAYNAME);
    wchar_t near_one[LOCALE_NAME_MAX_LENGTH] = {};
    if (name.empty() && ResolveLocaleName(tag.c_str(), near_one, LOCALE_NAME_MAX_LENGTH) > 0) {
        name = locale_info(near_one, LOCALE_SLOCALIZEDDISPLAYNAME);
    }
    return name.empty() ? tag : name;
}

std::vector<Named> formats(bool in_itself) {
    std::vector<std::wstring> tags;
    EnumSystemLocalesEx(take_locale, LOCALE_WINDOWS, reinterpret_cast<LPARAM>(&tags), nullptr);
    std::vector<Named> out;
    for (std::wstring& tag : tags) {
        DWORD neutral = 0;
        if (!valid_tag(tag) || GetLocaleInfoEx(tag.c_str(), LOCALE_INEUTRAL | LOCALE_RETURN_NUMBER, reinterpret_cast<wchar_t*>(&neutral), sizeof(neutral) / sizeof(wchar_t)) == 0 || neutral != 0) {
            continue; // a language without a country has no formats; "de-DE_phoneb" is an order of sorting
        }
        std::wstring name = language_name(tag);
        if (const std::wstring own = in_itself ? locale_info(tag.c_str(), LOCALE_SNATIVEDISPLAYNAME) : std::wstring(); !own.empty() && own != name) {
            name += L"  \xB7  " + own;
        }
        out.push_back({std::move(tag), std::move(name)});
    }
    by_name(out);
    return out;
}

std::wstring pattern_now(Pattern which) {
    return locale_info(LOCALE_NAME_USER_DEFAULT, type_of(which));
}

std::wstring pattern_text(Pattern which, const std::wstring& pattern) {
    wchar_t text[256] = {};
    const wchar_t* as = pattern.empty() ? nullptr : pattern.c_str();
    const int n = which == Pattern::short_date || which == Pattern::long_date ? GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, nullptr, as, text, 256, nullptr)
                                                                          : GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, 0, nullptr, as, text, 256);
    return n > 0 ? std::wstring(text) : pattern;
}

std::vector<Named> patterns(Pattern which) {
    std::vector<std::wstring> found = {pattern_now(which)}; // the one in use may be the user's own
    const std::wstring locale = format_now();
    const auto to = reinterpret_cast<LPARAM>(&found);
    switch (which) {
    case Pattern::short_date: EnumDateFormatsExEx(take_date, locale.c_str(), DATE_SHORTDATE, to); break;
    case Pattern::long_date: EnumDateFormatsExEx(take_date, locale.c_str(), DATE_LONGDATE, to); break;
    case Pattern::short_time: EnumTimeFormatsEx(take_text, locale.c_str(), TIME_NOSECONDS, to); break;
    case Pattern::long_time: EnumTimeFormatsEx(take_text, locale.c_str(), 0, to); break;
    }
    std::vector<Named> out;
    for (std::wstring& pattern : found) {
        if (!pattern.empty() && std::none_of(out.begin(), out.end(), [&pattern](const Named& known) { return known.id == pattern; })) {
            // the pattern beside it: on some days two of them look the same
            std::wstring name = pattern_text(which, pattern) + L"  (" + pattern + L")";
            out.push_back({std::move(pattern), std::move(name)});
        }
    }
    return out;
}

unsigned long set_pattern(Pattern which, const std::wstring& pattern) {
    return set_format(type_of(which), pattern);
}

unsigned first_day() {
    const std::wstring day = locale_info(LOCALE_NAME_USER_DEFAULT, LOCALE_IFIRSTDAYOFWEEK);
    return day.size() == 1 && day[0] >= L'0' && day[0] <= L'6' ? static_cast<unsigned>(day[0] - L'0') : 0U;
}

std::wstring day_name(unsigned day) {
    // in the language of Windows' windows, not of the format
    wchar_t locale[LOCALE_NAME_MAX_LENGTH] = {};
    return LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT), locale, LOCALE_NAME_MAX_LENGTH, 0) > 0 ? locale_info(locale, LOCALE_SDAYNAME1 + day % 7) : std::wstring();
}

unsigned long set_first_day(unsigned day) {
    return set_format(LOCALE_IFIRSTDAYOFWEEK, std::to_wstring(day % 7));
}

// ---- languages and keyboards ----

std::vector<UserLanguage> user_languages() {
    std::vector<UserLanguage> out;
    const auto list = reg_read(kLanguages, L"Languages");
    if (!list || !list.value() || list.value()->type != REG_MULTI_SZ) {
        return out;
    }
    std::wstring all(list.value()->data.size() / sizeof(wchar_t), L'\0');
    memcpy(all.data(), list.value()->data.data(), all.size() * sizeof(wchar_t));
    for (std::size_t at = 0; at < all.size() && all[at] != 0;) {
        const std::size_t end = std::min(all.find(L'\0', at), all.size());
        UserLanguage language;
        language.tag = all.substr(at, end - at);
        at = end + 1;
        const std::wstring key = std::wstring(kLanguages) + L'\\' + language.tag;
        language.name = language_name(language.tag);
        std::vector<std::pair<std::uint32_t, std::wstring>> boards; // Windows numbers them in their order
        if (const auto names = reg_value_names(key)) {
            for (const std::wstring& name : names.value()) {
                const auto value = valid_keyboard(name) ? reg_read(key, name) : Result<std::optional<RegValue>>(std::optional<RegValue>{});
                if (value && value.value()) {
                    boards.emplace_back(reg_as_dword(*value.value()).value_or(0), name);
                }
            }
        }
        std::sort(boards.begin(), boards.end());
        for (auto& [order, id] : boards) {
            std::wstring name = keyboard_name(id);
            language.keyboards.push_back({std::move(id), std::move(name)});
        }
        out.push_back(std::move(language));
    }
    return out;
}

std::vector<Named> keyboards_for(const UserLanguage& language) {
    const std::wstring number = language_number(language);
    if (number.empty()) {
        return {};
    }
    std::vector<Named> own, others;
    if (const auto methods = reg_subkeys(kMethods)) {
        for (const std::wstring& method : methods.value()) {
            const auto profiles = reg_subkeys(std::wstring(kMethods) + L'\\' + method + L"\\LanguageProfile\\0x0000" + number);
            for (const std::wstring& profile : profiles ? profiles.value() : std::vector<std::wstring>()) {
                if (std::wstring id = number + L':' + method + profile; valid_keyboard(id)) {
                    std::wstring name = keyboard_name(id);
                    own.push_back({std::move(id), std::move(name)});
                }
            }
        }
    }
    if (const auto layouts = reg_subkeys(kLayouts)) {
        for (const std::wstring& layout : layouts.value()) {
            if (std::wstring id = number + L':' + layout; valid_keyboard(id)) {
                std::wstring name = keyboard_name(id);
                const bool belongs = iequals(std::wstring_view(layout).substr(4), number);
                (belongs ? own : others).push_back({std::move(id), std::move(name)});
            }
        }
    }
    by_name(own);
    by_name(others);
    own.insert(own.end(), std::make_move_iterator(others.begin()), std::make_move_iterator(others.end()));
    std::erase_if(own, [&language](const Named& board) {
        return std::any_of(language.keyboards.begin(), language.keyboards.end(), [&board](const Named& has) { return iequals(has.id, board.id); });
    });
    return own;
}

std::wstring display_language() {
    wchar_t locale[LOCALE_NAME_MAX_LENGTH] = {};
    return LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT), locale, LOCALE_NAME_MAX_LENGTH, 0) > 0 ? std::wstring(locale) : std::wstring();
}

std::vector<Named> display_languages() {
    std::vector<std::wstring> tags;
    EnumUILanguagesW([](wchar_t* text, LONG_PTR to) -> BOOL { return take_text(text, static_cast<LPARAM>(to)); }, MUI_LANGUAGE_NAME, reinterpret_cast<LONG_PTR>(&tags));
    std::vector<Named> out;
    for (std::wstring& tag : tags) {
        std::wstring name = language_name(tag);
        out.push_back({std::move(tag), std::move(name)});
    }
    by_name(out);
    return out;
}

bool run_script(const std::wstring& script) {
    if (script.empty()) {
        return false;
    }
    const auto ran = run_and_wait(system_file(L"WindowsPowerShell\\v1.0\\powershell.exe"), L"-NoProfile -NonInteractive -ExecutionPolicy Bypass -Command \"" + script + L"\"");
    return ran && ran.value() == 0;
}

} // namespace wincpp::settings
