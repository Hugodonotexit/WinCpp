#include "doc.h"

#include <windows.h>

namespace wincpp::notepad {

namespace {

std::optional<std::wstring> from_code_page(UINT code_page, DWORD flags, std::string_view bytes) {
    if (bytes.empty()) {
        return std::wstring();
    }
    if (bytes.size() > static_cast<std::size_t>(INT_MAX)) {
        return std::nullopt;
    }
    const int size = static_cast<int>(bytes.size());
    const int n = MultiByteToWideChar(code_page, flags, bytes.data(), size, nullptr, 0);
    if (n <= 0) {
        return std::nullopt;
    }
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    if (MultiByteToWideChar(code_page, flags, bytes.data(), size, out.data(), n) != n) {
        return std::nullopt;
    }
    return out;
}

std::optional<std::string> to_code_page(UINT code_page, std::wstring_view text) {
    if (text.empty()) {
        return std::string();
    }
    if (text.size() > static_cast<std::size_t>(INT_MAX)) {
        return std::nullopt;
    }
    const int size = static_cast<int>(text.size());
    const int n = WideCharToMultiByte(code_page, 0, text.data(), size, nullptr, 0, nullptr, nullptr);
    if (n <= 0) {
        return std::nullopt;
    }
    std::string out(static_cast<std::size_t>(n), '\0');
    if (WideCharToMultiByte(code_page, 0, text.data(), size, out.data(), n, nullptr, nullptr) != n) {
        return std::nullopt;
    }
    return out;
}

/// UTF-16 from bytes; no value for an odd length or a surrogate without its other half.
std::optional<std::wstring> utf16(std::string_view bytes, bool big_endian) {
    if (bytes.size() % 2 != 0) {
        return std::nullopt;
    }
    std::wstring out;
    out.reserve(bytes.size() / 2);
    for (std::size_t i = 0; i < bytes.size(); i += 2) {
        const auto a = static_cast<unsigned char>(bytes[i]), b = static_cast<unsigned char>(bytes[i + 1]);
        out += static_cast<wchar_t>(big_endian ? (a << 8 | b) : (b << 8 | a));
    }
    for (std::size_t i = 0; i < out.size(); ++i) {
        const bool high = out[i] >= 0xD800 && out[i] <= 0xDBFF, low = out[i] >= 0xDC00 && out[i] <= 0xDFFF;
        if (low || (high && (i + 1 >= out.size() || out[i + 1] < 0xDC00 || out[i + 1] > 0xDFFF))) {
            return std::nullopt;
        }
        if (high) {
            ++i;
        }
    }
    return out;
}

wchar_t lower(wchar_t c) noexcept {
    // CharLowerW takes one character in place of a pointer when the high word is zero
    return static_cast<wchar_t>(reinterpret_cast<UINT_PTR>(CharLowerW(reinterpret_cast<LPWSTR>(static_cast<UINT_PTR>(c)))));
}

} // namespace

std::wstring_view encoding_name(Encoding encoding) noexcept {
    switch (encoding) {
    case Encoding::utf8: return L"UTF-8";
    case Encoding::utf8_bom: return L"UTF-8 BOM";
    case Encoding::utf16_le: return L"UTF-16 LE";
    case Encoding::utf16_be: return L"UTF-16 BE";
    default: return L"ANSI";
    }
}

std::optional<Decoded> decode(std::string_view bytes) {
    std::optional<Decoded> out;
    if (bytes.starts_with("\xEF\xBB\xBF")) {
        if (auto text = from_code_page(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.substr(3))) {
            out = Decoded{std::move(*text), Encoding::utf8_bom};
        }
    } else if (bytes.starts_with("\xFF\xFE")) {
        if (auto text = utf16(bytes.substr(2), false)) {
            out = Decoded{std::move(*text), Encoding::utf16_le};
        }
    } else if (bytes.starts_with("\xFE\xFF")) {
        if (auto text = utf16(bytes.substr(2), true)) {
            out = Decoded{std::move(*text), Encoding::utf16_be};
        }
    } else if (auto text = from_code_page(CP_UTF8, MB_ERR_INVALID_CHARS, bytes)) {
        out = Decoded{std::move(*text), Encoding::utf8};
    } else if (auto ansi = from_code_page(CP_ACP, 0, bytes)) {
        out = Decoded{std::move(*ansi), Encoding::ansi};
    }
    if (out && out->text.find(L'\0') != std::wstring::npos) {
        return std::nullopt; // a program or a picture, not text
    }
    return out;
}

std::optional<std::string> encode(std::wstring_view text, Encoding encoding) {
    switch (encoding) {
    case Encoding::utf8:
        return to_code_page(CP_UTF8, text);
    case Encoding::utf8_bom: {
        auto body = to_code_page(CP_UTF8, text);
        return body ? std::optional("\xEF\xBB\xBF" + *body) : std::nullopt;
    }
    case Encoding::utf16_le:
    case Encoding::utf16_be: {
        const bool big = encoding == Encoding::utf16_be;
        std::string out = big ? "\xFE\xFF" : "\xFF\xFE";
        out.reserve(2 + text.size() * 2);
        for (const wchar_t c : text) {
            const char high = static_cast<char>(c >> 8), low = static_cast<char>(c & 0xFF);
            out += big ? high : low;
            out += big ? low : high;
        }
        return out;
    }
    default: {
        auto bytes = to_code_page(CP_ACP, text);
        // a UTF-8 system code page forbids the "used a default character" flag, so compare the way back instead
        if (!bytes || from_code_page(CP_ACP, 0, *bytes) != std::wstring(text)) {
            return std::nullopt;
        }
        return bytes;
    }
    }
}

bool uses_lf(std::wstring_view text) noexcept {
    return text.find(L'\n') != std::wstring_view::npos && text.find(L"\r\n") == std::wstring_view::npos;
}

std::wstring with_line_ends(std::wstring_view text, bool crlf) {
    std::wstring out;
    out.reserve(text.size() + text.size() / 16);
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'\r' || text[i] == L'\n') {
            if (text[i] == L'\r' && i + 1 < text.size() && text[i + 1] == L'\n') {
                ++i;
            }
            out += crlf ? L"\r\n" : L"\n";
        } else {
            out += text[i];
        }
    }
    return out;
}

Replaced replace_all(std::wstring_view text, std::wstring_view needle, std::wstring_view with) {
    Replaced out{{}, 0};
    if (needle.empty()) {
        out.text = text;
        return out;
    }
    std::wstring low_needle(needle);
    for (wchar_t& c : low_needle) {
        c = lower(c);
    }
    std::size_t i = 0;
    while (i < text.size()) {
        bool match = text.size() - i >= low_needle.size();
        for (std::size_t k = 0; match && k < low_needle.size(); ++k) {
            match = lower(text[i + k]) == low_needle[k];
        }
        if (match) {
            out.text += with;
            i += low_needle.size();
            ++out.count;
        } else {
            out.text += text[i++];
        }
    }
    return out;
}

std::wstring path_key(std::wstring_view path) {
    std::wstring s(path);
    for (wchar_t& c : s) {
        if (c == L'/') {
            c = L'\\';
        }
    }
    if (s.starts_with(LR"(\\?\UNC\)")) {
        s = LR"(\\)" + s.substr(8);
    } else if (s.starts_with(LR"(\\?\)")) {
        s = s.substr(4);
    }
    while (!s.empty() && s.back() == L'\\') {
        s.pop_back();
    }
    if (!s.empty()) {
        CharLowerBuffW(s.data(), static_cast<DWORD>(s.size()));
    }
    return s;
}

std::wstring file_key(const std::filesystem::path& path) {
    std::error_code ec;
    std::filesystem::path full = std::filesystem::weakly_canonical(path, ec);
    if (ec) {
        full = std::filesystem::absolute(path, ec);
        if (ec) {
            full = path;
        }
    }
    return path_key(full.native());
}

} // namespace wincpp::notepad
