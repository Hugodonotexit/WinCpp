// Translated texts. Every text has a key in common/lang/en.txt and a line in every other language file;
// the build fails when one is missing (scripts/gen-texts.ps1).
//   t(Text::du_files)                       the text in the current language
//   tf<Text::mft_not_ntfs>(drive, code)     the same with {0}, {1} filled in; a wrong argument count does not compile
#pragma once
#include <array>
#include <concepts>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include <wincpp/texts.gen.h>

namespace wincpp {

/// The language of the texts: the one Windows shows its own UI in, until set_lang() is called.
Lang current_lang() noexcept;
void set_lang(Lang lang) noexcept;
/// "ru" or "zh-TW" to a language; a regional code falls back to its language ("ru-RU" -> ru).
std::optional<Lang> lang_from_code(std::string_view code) noexcept;
Lang system_lang() noexcept;

inline std::wstring_view t(Text id) noexcept {
    return kTexts[static_cast<std::size_t>(current_lang())][static_cast<std::size_t>(id)];
}

/// Replaces {N} with args[N]. A number with no argument stays as written.
std::wstring format_text(std::wstring_view fmt, std::span<const std::wstring> args);

namespace detail {
std::wstring to_arg(std::wstring_view s);
std::wstring to_arg(std::string_view utf8);
std::wstring to_arg(wchar_t c);
template <std::integral T>
    requires(!std::same_as<T, wchar_t> && !std::same_as<T, char> && !std::same_as<T, bool>)
std::wstring to_arg(T v) {
    return std::to_wstring(v);
}
} // namespace detail

template <Text Id, class... Args>
std::wstring tf(const Args&... args) {
    static_assert(sizeof...(Args) == kTextArgs[static_cast<std::size_t>(Id)], "this text takes another number of arguments");
    const std::array<std::wstring, sizeof...(Args)> list{detail::to_arg(args)...};
    return format_text(t(Id), list);
}

} // namespace wincpp
