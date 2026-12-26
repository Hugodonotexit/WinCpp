// The Time and language page without Windows: what its administrator jobs are called, and the PowerShell lines that
// change the list of languages. Windows has no documented call for that list; its International module is the
// documented way. Everything put into a line is checked first: a name holds letters, digits, '-', ':', '{' and '}'.
#pragma once
#include <optional>
#include <string>
#include <string_view>

namespace wincpp::settings {

/// What `wincpp-settings --clock <name>` does, started with administrator rights by the page's switches.
enum class ClockJob { auto_on, auto_off, zone_on, zone_off, sync };
std::wstring_view clock_job_name(ClockJob job) noexcept;
/// The job a command line asks for; nothing for any other command line.
std::optional<ClockJob> clock_job_from(std::wstring_view arguments);

/// Whether the clock is set from the internet, from the Type value of Windows' time service.
bool clock_is_automatic(std::wstring_view type) noexcept;

/// "{8-4-4-4-12}" in hexadecimal digits.
bool is_guid(std::wstring_view text) noexcept;

/// A language or format name as Windows writes them ("en-AU", "ca-ES-valencia").
bool valid_tag(std::wstring_view tag) noexcept;
/// A keyboard as Windows' language list writes it: "0409:00000409", or "0411:{...}{...}" for an input method.
bool valid_keyboard(std::wstring_view keyboard) noexcept;

enum class LanguageDeed { add, remove, up, down, add_keyboard, remove_keyboard };
/// The PowerShell command for a change of the list; empty when a name is not valid. It ends with 0 when done.
std::wstring language_script(LanguageDeed deed, std::wstring_view tag, std::wstring_view keyboard = {});
/// The same for the regional format, and for the language Windows' own windows use after the next sign-in.
std::wstring format_script(std::wstring_view tag);
std::wstring display_script(std::wstring_view tag);


} // namespace wincpp::settings
