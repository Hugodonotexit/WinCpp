// The clock, the time zone, the region with its formats, and the languages with their keyboards, as Windows keeps them.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "setregion.h"

namespace wincpp::settings {

/// Something to pick from a long list: what Windows calls it, and its name in Windows' language.
struct Named {
    std::wstring id, name;
};

/// The date and the time of day as the user's formats write them.
std::wstring clock_text();
bool clock_automatic();
/// Whether Windows finds the time zone by itself; nothing where it has no such service.
std::optional<bool> zone_automatic();
/// Starts this program again with administrator rights for `job` (Windows asks) and waits. Runs off the window's thread. The
/// value is 0, or an error code; ERROR_CANCELLED when the user said no.
unsigned long run_clock_job(ClockJob job);
/// The job itself, in the process that has the rights. The value is the exit code.
int clock_job(ClockJob job);

struct ZoneNow {
    std::wstring id, name;
    bool has_summer = false, summer = false; // the zone knows summer time; the clock follows it
};
ZoneNow zone_now();
/// Every time zone, from west to east.
std::vector<Named> zones();
/// Sets the zone; `summer` says whether the clock follows its summer time.
unsigned long set_zone(const std::wstring& id, bool summer);

std::wstring country_now(); // two letters
std::wstring country_name(const std::wstring& id);
std::vector<Named> countries();
unsigned long set_country(const std::wstring& id);

/// The regional format, by its language and country, and all there are.
std::wstring format_now();
std::wstring language_name(const std::wstring& tag);
/// With `in_itself` each name is followed by the one the language has for itself.
std::vector<Named> formats(bool in_itself);

/// One of the formats a user may change alone. The patterns the regional format offers, shown as today or now.
enum class Pattern { short_date, long_date, short_time, long_time };
std::wstring pattern_now(Pattern which);
std::wstring pattern_text(Pattern which, const std::wstring& pattern);
std::vector<Named> patterns(Pattern which);
unsigned long set_pattern(Pattern which, const std::wstring& pattern);
/// 0 is Monday.
unsigned first_day();
std::wstring day_name(unsigned day);
unsigned long set_first_day(unsigned day);

struct UserLanguage {
    std::wstring tag, name;
    std::vector<Named> keyboards; // none: it uses those of the others
};
std::vector<UserLanguage> user_languages();
/// The keyboards and input methods that can be added to a language; those that belong to it first.
std::vector<Named> keyboards_for(const UserLanguage& language);
/// The language of Windows' own windows, and those it has the texts of.
std::wstring display_language();
std::vector<Named> display_languages();
/// Runs one of setregion.h's scripts, off the window's thread. False when Windows did not take the change.
bool run_script(const std::wstring& script);

} // namespace wincpp::settings
