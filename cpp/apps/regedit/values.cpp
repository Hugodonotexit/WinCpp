#include "values.h"

#include <algorithm>

#include <windows.h>

namespace wincpp::regedit {

namespace {

constexpr std::wstring_view kTypes[] = {L"REG_NONE", L"REG_SZ", L"REG_EXPAND_SZ", L"REG_BINARY", L"REG_DWORD", L"REG_DWORD_BIG_ENDIAN", L"REG_LINK",
    L"REG_MULTI_SZ", L"REG_RESOURCE_LIST", L"REG_FULL_RESOURCE_DESCRIPTOR", L"REG_RESOURCE_REQUIREMENTS_LIST", L"REG_QWORD"};

/// The bytes as UTF-16 units; an odd last byte is dropped.
std::wstring units(const Bytes& data) {
    std::wstring out;
    out.reserve(data.size() / 2);
    for (std::size_t i = 0; i + 1 < data.size(); i += 2) {
        out += static_cast<wchar_t>(data[i] | data[i + 1] << 8);
    }
    return out;
}

Bytes bytes_of(std::wstring_view text) {
    Bytes out;
    out.reserve(text.size() * 2);
    for (const wchar_t c : text) {
        out.push_back(static_cast<std::uint8_t>(c & 0xFF));
        out.push_back(static_cast<std::uint8_t>(c >> 8));
    }
    return out;
}

std::wstring hex(std::uint64_t value) {
    wchar_t buffer[24] = {};
    swprintf_s(buffer, L"0x%llx", value);
    return buffer;
}

int hex_digit(wchar_t c) noexcept {
    if (c >= L'0' && c <= L'9') { return c - L'0'; }
    if (c >= L'a' && c <= L'f') { return c - L'a' + 10; }
    if (c >= L'A' && c <= L'F') { return c - L'A' + 10; }
    return -1;
}

bool blank(wchar_t c) noexcept {
    return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n';
}

/// Decimal, or hex after 0x. No sign, no stray characters, no overflow.
std::optional<std::uint64_t> number(std::wstring_view s) noexcept {
    while (!s.empty() && blank(s.front())) { s.remove_prefix(1); }
    while (!s.empty() && blank(s.back())) { s.remove_suffix(1); }
    const bool is_hex = s.starts_with(L"0x");
    if (is_hex) {
        s.remove_prefix(2);
    }
    if (s.empty()) {
        return std::nullopt;
    }
    const std::uint64_t base = is_hex ? 16 : 10;
    std::uint64_t value = 0;
    for (const wchar_t c : s) {
        const int d = hex_digit(c);
        if (d < 0 || static_cast<std::uint64_t>(d) >= base || value > (UINT64_MAX - static_cast<std::uint64_t>(d)) / base) {
            return std::nullopt;
        }
        value = value * base + static_cast<std::uint64_t>(d);
    }
    return value;
}

} // namespace

std::wstring_view type_name(std::uint32_t type) noexcept {
    return type < std::size(kTypes) ? kTypes[type] : std::wstring_view(L"?");
}

std::wstring show(std::uint32_t type, const Bytes& data) {
    switch (type) {
    case REG_SZ:
    case REG_EXPAND_SZ: {
        std::wstring text = units(data);
        return text.substr(0, text.find(L'\0'));
    }
    case REG_MULTI_SZ: {
        std::wstring text = units(data);
        while (!text.empty() && text.back() == L'\0') {
            text.pop_back();
        }
        std::replace(text.begin(), text.end(), L'\0', L'|');
        return text;
    }
    case REG_DWORD:
        if (data.size() == 4) {
            return hex(static_cast<std::uint32_t>(data[0]) | static_cast<std::uint32_t>(data[1]) << 8 | static_cast<std::uint32_t>(data[2]) << 16 |
                       static_cast<std::uint32_t>(data[3]) << 24);
        }
        break;
    case REG_QWORD:
        if (data.size() == 8) {
            std::uint64_t value = 0;
            for (std::size_t i = 0; i < 8; ++i) {
                value |= static_cast<std::uint64_t>(data[i]) << (8 * i);
            }
            return hex(value);
        }
        break;
    default:
        break;
    }
    std::wstring out;
    out.reserve(data.size() * 3);
    for (const std::uint8_t b : data) {
        if (!out.empty()) {
            out += L' ';
        }
        out += L"0123456789abcdef"[b >> 4];
        out += L"0123456789abcdef"[b & 15];
    }
    return out;
}

std::optional<Bytes> parse(std::uint32_t type, std::wstring_view typed) {
    switch (type) {
    case REG_SZ:
    case REG_EXPAND_SZ:
        return bytes_of(std::wstring(typed) + L'\0');
    case REG_MULTI_SZ: {
        if (typed.empty()) {
            return Bytes{0, 0};
        }
        std::wstring text(typed);
        std::replace(text.begin(), text.end(), L'|', L'\0');
        text.append(2, L'\0');
        return bytes_of(text);
    }
    case REG_DWORD: {
        const auto value = number(typed);
        if (!value || *value > UINT32_MAX) {
            return std::nullopt;
        }
        return Bytes{static_cast<std::uint8_t>(*value), static_cast<std::uint8_t>(*value >> 8), static_cast<std::uint8_t>(*value >> 16), static_cast<std::uint8_t>(*value >> 24)};
    }
    case REG_QWORD: {
        const auto value = number(typed);
        if (!value) {
            return std::nullopt;
        }
        Bytes out(8);
        for (std::size_t i = 0; i < 8; ++i) {
            out[i] = static_cast<std::uint8_t>(*value >> (8 * i));
        }
        return out;
    }
    default: {
        Bytes out;
        int high = -1;
        for (const wchar_t c : typed) {
            if (blank(c)) {
                continue;
            }
            const int d = hex_digit(c);
            if (d < 0) {
                return std::nullopt;
            }
            if (high < 0) {
                high = d;
            } else {
                out.push_back(static_cast<std::uint8_t>(high << 4 | d));
                high = -1;
            }
        }
        return high < 0 ? std::optional(std::move(out)) : std::nullopt; // half a byte is left over
    }
    }
}

Bytes empty_value(std::uint32_t type) {
    switch (type) {
    case REG_DWORD: return Bytes(4, 0);
    case REG_QWORD: return Bytes(8, 0);
    case REG_BINARY: return {};
    default: return Bytes(2, 0); // an empty string is its end mark
    }
}

std::size_t depth(std::wstring_view path) noexcept {
    return static_cast<std::size_t>(std::count(path.begin(), path.end(), L'\\'));
}

bool may_remove(std::wstring_view path) noexcept {
    return depth(path) >= 2;
}

std::wstring_view leaf(std::wstring_view path) noexcept {
    const std::size_t slash = path.rfind(L'\\');
    return slash == std::wstring_view::npos ? path : path.substr(slash + 1);
}

bool valid_key_name(std::wstring_view name) noexcept {
    return !name.empty() && name.size() <= 255 && name.find(L'\\') == std::wstring_view::npos && name.find(L'\0') == std::wstring_view::npos;
}

std::wstring security_object(std::wstring_view path) {
    const std::size_t slash = path.find(L'\\');
    const std::wstring_view root = path.substr(0, slash);
    const std::wstring_view short_root = root == L"HKEY_CLASSES_ROOT" ? L"CLASSES_ROOT" : root == L"HKEY_CURRENT_USER" ? L"CURRENT_USER" :
                                         root == L"HKEY_LOCAL_MACHINE" ? L"MACHINE" : root == L"HKEY_USERS" ? L"USERS" : L"CONFIG";
    std::wstring out(short_root);
    if (slash != std::wstring_view::npos && slash + 1 < path.size()) {
        out += L'\\';
        out += path.substr(slash + 1);
    }
    return out;
}

std::wstring lower(std::wstring_view text) {
    std::wstring out(text);
    if (!out.empty()) {
        CharLowerBuffW(out.data(), static_cast<DWORD>(out.size()));
    }
    return out;
}

Search::Search(std::wstring_view needle, std::vector<std::wstring> stack) : stack_(std::move(stack)), needle_(lower(needle)) {}

std::optional<Hit> Search::step(const Subkeys& subkeys, const Values& values, const std::atomic<bool>& stop) {
    for (;;) {
        if (!found_.empty()) {
            Hit hit = std::move(found_.back());
            found_.pop_back();
            return hit;
        }
        if (stop.load(std::memory_order_relaxed) || stack_.empty()) {
            return std::nullopt;
        }
        const std::wstring path = std::move(stack_.back());
        stack_.pop_back();

        std::vector<std::wstring> children = subkeys(path);
        std::sort(children.begin(), children.end(), [](const std::wstring& a, const std::wstring& b) { return lower(a) > lower(b); });
        for (const std::wstring& child : children) { // the first in the alphabet goes on last: it is visited next
            stack_.push_back(path + L'\\' + child);
        }

        for (auto& [name, data] : values(path)) {
            if (lower(name).find(needle_) != std::wstring::npos || lower(data).find(needle_) != std::wstring::npos) {
                found_.emplace_back(path, std::move(name));
            }
        }
        std::sort(found_.begin(), found_.end(), [](const Hit& a, const Hit& b) { return lower(*a.second) > lower(*b.second); });

        if (lower(leaf(path)).find(needle_) != std::wstring::npos) {
            return Hit{path, std::nullopt};
        }
    }
}

} // namespace wincpp::regedit
