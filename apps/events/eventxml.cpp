#include "eventxml.h"

#include <vector>

#include <windows.h>

namespace wincpp::events {

std::optional<std::wstring_view> field(std::wstring_view xml, std::wstring_view tag, std::optional<std::wstring_view> attr) {
    const std::wstring open = L"<" + std::wstring(tag);
    std::size_t at = 0;
    for (;;) {
        at = xml.find(open, at);
        if (at == std::wstring_view::npos) {
            return std::nullopt;
        }
        at += open.size();
        // "<Level" must not match "<LevelName"
        if (at < xml.size() && (xml[at] == L' ' || xml[at] == L'>' || xml[at] == L'/')) {
            break;
        }
    }
    const std::wstring_view rest = xml.substr(at);
    const std::size_t end = rest.find(L'>');
    if (end == std::wstring_view::npos) {
        return std::nullopt;
    }
    if (!attr) {
        if (end > 0 && rest[end - 1] == L'/') {
            return std::nullopt; // <Tag/> has no text
        }
        const std::wstring_view body = rest.substr(end + 1);
        return body.substr(0, body.find(L'<'));
    }
    const std::wstring_view head = rest.substr(0, end);
    const std::wstring key = L" " + std::wstring(*attr) + L"=";
    const std::size_t found = head.find(key);
    if (found == std::wstring_view::npos || found + key.size() >= head.size()) {
        return std::nullopt;
    }
    const wchar_t quote = head[found + key.size()];
    if (quote != L'\'' && quote != L'"') {
        return std::nullopt;
    }
    const std::wstring_view value = head.substr(found + key.size() + 1);
    const std::size_t close = value.find(quote);
    if (close == std::wstring_view::npos) {
        return std::nullopt;
    }
    return value.substr(0, close);
}

std::optional<Utc> parse_time(std::wstring_view s) {
    std::vector<unsigned> parts;
    unsigned current = 0;
    bool digits = false;
    for (const wchar_t c : s) {
        if (c >= L'0' && c <= L'9') {
            if (current > 100'000) {
                return std::nullopt;
            }
            current = current * 10 + static_cast<unsigned>(c - L'0');
            digits = true;
        } else if (c == L'-' || c == L'T' || c == L':' || c == L'.' || c == L'Z') {
            if (digits) {
                parts.push_back(current);
            }
            current = 0;
            digits = false;
            if (c == L'.' || parts.size() == 6) {
                break; // the fraction of a second is not shown
            }
        } else {
            return std::nullopt;
        }
    }
    if (digits && parts.size() < 6) {
        parts.push_back(current);
    }
    if (parts.size() != 6 || parts[0] < 1601 || parts[0] > 9999 || parts[1] < 1 || parts[1] > 12 || parts[2] < 1 || parts[2] > 31 || parts[3] > 23 ||
        parts[4] > 59 || parts[5] > 59) {
        return std::nullopt;
    }
    const auto n = [&](std::size_t i) { return static_cast<unsigned short>(parts[i]); };
    return Utc{n(0), n(1), n(2), n(3), n(4), n(5)};
}

Level level_of(std::wstring_view number) noexcept {
    if (number == L"1") { return Level::critical; }
    if (number == L"2") { return Level::error; }
    if (number == L"3") { return Level::warning; }
    if (number == L"5") { return Level::verbose; }
    return Level::information;
}

std::wstring lower(std::wstring_view s) {
    std::wstring out(s);
    if (!out.empty()) {
        CharLowerBuffW(out.data(), static_cast<DWORD>(out.size()));
    }
    return out;
}

bool matches(std::wstring_view lowered_xml, std::wstring_view lowered_needle) noexcept {
    return lowered_needle.empty() || lowered_xml.find(lowered_needle) != std::wstring_view::npos;
}

} // namespace wincpp::events
