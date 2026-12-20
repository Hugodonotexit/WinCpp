// What Notepad knows about a text file apart from its window: how it was stored, how files are told apart,
// replacing. Testable without a window.
#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace wincpp::notepad {

/// How the file was stored; saving keeps it, so opening and saving changes nothing else.
enum class Encoding { utf8, utf8_bom, utf16_le, utf16_be, ansi };
std::wstring_view encoding_name(Encoding encoding) noexcept;

struct Decoded {
    std::wstring text;
    Encoding encoding;
    bool operator==(const Decoded&) const = default;
};
/// No value when the bytes are not a text file (a zero character, half a UTF-16 pair).
std::optional<Decoded> decode(std::string_view bytes);
/// No value when the ANSI code page cannot hold the text.
std::optional<std::string> encode(std::wstring_view text, Encoding encoding);

/// Whether the file used bare \n line ends.
bool uses_lf(std::wstring_view text) noexcept;
/// Every line end (\r\n, \r, \n) as `\n`, or as `\r\n` when `crlf`. A rich edit hands text out with bare \r.
std::wstring with_line_ends(std::wstring_view text, bool crlf);

struct Replaced {
    std::wstring text;
    std::size_t count;
};
/// Replaces every match of `needle`, whatever its case.
Replaced replace_all(std::wstring_view text, std::wstring_view needle, std::wstring_view with);

/// A path as it is compared: Windows file names ignore case, and `/`, `\\?\` and a trailing slash change nothing.
std::wstring path_key(std::wstring_view path);
/// path_key() of the absolute path, spelled as the disk spells it when the file exists.
std::wstring file_key(const std::filesystem::path& path);

} // namespace wincpp::notepad
