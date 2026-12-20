#include <wincpp/text.h>

#include <atomic>
#include <initializer_list>

#include <windows.h>

#include <wincpp/utf16.h>

namespace wincpp {

namespace {

constexpr std::size_t kUnset = static_cast<std::size_t>(-1);
std::atomic<std::size_t> g_lang{kUnset};

char lower(char c) noexcept {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool same_code(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (lower(a[i]) != lower(b[i])) {
            return false;
        }
    }
    return true;
}

std::optional<Lang> find_code(std::string_view code) noexcept {
    for (std::size_t i = 0; i < kLangCount; ++i) {
        if (same_code(kLangCodes[i], code)) {
            return static_cast<Lang>(i);
        }
    }
    return std::nullopt;
}

} // namespace

std::optional<Lang> lang_from_code(std::string_view code) noexcept {
    if (const auto exact = find_code(code)) {
        return exact;
    }
    const std::string_view language = code.substr(0, code.find('-'));
    if (same_code(language, "zh")) {
        // Hong Kong, Macao and every "Hant" locale write traditional characters, as Taiwan does
        const std::string_view rest = code.substr(language.size());
        for (const std::string_view mark : {"-TW", "-HK", "-MO", "-Hant"}) {
            if (rest.size() >= mark.size() && same_code(rest.substr(0, mark.size()), mark)) {
                if (const auto traditional = find_code("zh-TW")) {
                    return traditional;
                }
            }
        }
    }
    return find_code(language);
}

Lang system_lang() noexcept {
    wchar_t name[LOCALE_NAME_MAX_LENGTH] = {};
    if (LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT), name, LOCALE_NAME_MAX_LENGTH, 0) > 0) {
        char ascii[LOCALE_NAME_MAX_LENGTH] = {};
        std::size_t n = 0;
        for (; name[n] != 0 && name[n] < 128 && n + 1 < LOCALE_NAME_MAX_LENGTH; ++n) {
            ascii[n] = static_cast<char>(name[n]);
        }
        if (const auto lang = lang_from_code(std::string_view(ascii, n))) {
            return *lang;
        }
    }
    return Lang::en;
}

Lang current_lang() noexcept {
    std::size_t lang = g_lang.load(std::memory_order_relaxed);
    if (lang == kUnset) {
        lang = static_cast<std::size_t>(system_lang());
        g_lang.store(lang, std::memory_order_relaxed);
    }
    return static_cast<Lang>(lang);
}

void set_lang(Lang lang) noexcept {
    g_lang.store(static_cast<std::size_t>(lang), std::memory_order_relaxed);
}

std::wstring format_text(std::wstring_view fmt, std::span<const std::wstring> args) {
    std::wstring out;
    out.reserve(fmt.size() + 32);
    for (std::size_t i = 0; i < fmt.size(); ++i) {
        if (fmt[i] == L'{') {
            std::size_t j = i + 1, n = 0;
            while (j < fmt.size() && fmt[j] >= L'0' && fmt[j] <= L'9' && j - i < 6) {
                n = n * 10 + static_cast<std::size_t>(fmt[j] - L'0');
                ++j;
            }
            if (j > i + 1 && j < fmt.size() && fmt[j] == L'}' && n < args.size()) {
                out += args[n];
                i = j;
                continue;
            }
        }
        out += fmt[i];
    }
    return out;
}

namespace detail {

std::wstring to_arg(std::wstring_view s) {
    return std::wstring(s);
}

std::wstring to_arg(std::string_view utf8) {
    return to_wide(utf8);
}

std::wstring to_arg(wchar_t c) {
    return std::wstring(1, c);
}

} // namespace detail

} // namespace wincpp
