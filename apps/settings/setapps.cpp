#include "setapps.h"

#include <algorithm>
#include <cwchar>
#include <set>
#include <utility>

namespace wincpp::settings {

namespace {

std::wstring lower_ascii(std::wstring_view s) {
    std::wstring out(s);
    for (wchar_t& c : out) {
        if (c >= L'A' && c <= L'Z') {
            c = static_cast<wchar_t>(c - L'A' + L'a');
        }
    }
    return out;
}

std::wstring_view trim(std::wstring_view s) noexcept {
    const auto first = s.find_first_not_of(L" \t");
    if (first == std::wstring_view::npos) {
        return {};
    }
    return s.substr(first, s.find_last_not_of(L" \t") - first + 1);
}

/// For one table cell: no control characters, not endless.
std::wstring clean(std::wstring_view s) {
    std::wstring out(trim(s).substr(0, 160));
    for (wchar_t& c : out) {
        if (c < L' ' || c == 0x7F) {
            c = L' ';
        }
    }
    return out;
}

} // namespace

std::vector<App> installed_apps(std::vector<RawApp> raw) {
    std::vector<App> out;
    std::set<std::pair<std::wstring, std::wstring>> seen; // lowered name and version
    for (RawApp& r : raw) {
        const std::wstring name = clean(r.name);
        if (name.empty() || trim(r.uninstall).empty() || r.system_component || !trim(r.parent).empty()) {
            continue;
        }
        if (!seen.emplace(lower_ascii(name), lower_ascii(trim(r.version))).second) {
            continue;
        }
        out.push_back({name, clean(r.publisher), clean(r.version), std::wstring(trim(r.uninstall)), r.size_kb, r.per_user, std::wstring(trim(r.icon))});
    }
    std::stable_sort(out.begin(), out.end(), [](const App& a, const App& b) { return lower_ascii(a.name) < lower_ascii(b.name); });
    return out;
}

std::wstring app_details(const App& app, wchar_t point) {
    std::wstring out = app.version;
    const auto add = [&](const std::wstring& part) {
        if (!part.empty()) {
            out += (out.empty() ? L"" : L" \x00B7 ") + part;
        }
    };
    add(app.publisher);
    if (app.size_kb > 0) {
        wchar_t text[48] = {};
        if (app.size_kb >= 1024 * 1024) {
            swprintf_s(text, L"%.1f GB", app.size_kb / (1024.0 * 1024.0));
        } else if (app.size_kb >= 1024) {
            swprintf_s(text, L"%.0f MB", app.size_kb / 1024.0);
        } else {
            swprintf_s(text, L"%u KB", app.size_kb);
        }
        std::wstring size = text;
        std::replace(size.begin(), size.end(), L'.', point);
        add(size);
    }
    return out;
}

std::optional<IconPlace> split_icon(std::wstring_view text) {
    text = trim(text);
    IconPlace out;
    if (const std::size_t comma = text.rfind(L','); comma != std::wstring_view::npos) {
        const std::wstring number(trim(text.substr(comma + 1)));
        wchar_t* end = nullptr;
        const long index = std::wcstol(number.c_str(), &end, 10);
        if (!number.empty() && *end == L'\0') { // else the comma is part of the file's name
            out.index = static_cast<int>(index);
            text = trim(text.substr(0, comma));
        }
    }
    if (text.size() >= 2 && text.front() == L'"' && text.back() == L'"') {
        text = text.substr(1, text.size() - 2);
    }
    if (text.empty() || text.starts_with(L"\\\\")) {
        return std::nullopt;
    }
    out.file = std::wstring(text);
    return out;
}

std::optional<Command> split_command(std::wstring_view command) {
    command = trim(command);
    if (command.empty() || command.size() > 8000 || command.find(L'\0') != std::wstring_view::npos) {
        return std::nullopt;
    }
    if (command.front() == L'"') {
        const std::size_t end = command.find(L'"', 1);
        if (end == std::wstring_view::npos || end == 1) {
            return std::nullopt;
        }
        return Command{std::wstring(command.substr(1, end - 1)), std::wstring(trim(command.substr(end + 1)))};
    }
    // unquoted: the program ends at ".exe" followed by a space or the end; else at the first space
    const std::wstring low = lower_ascii(command);
    for (std::size_t at = low.find(L".exe"); at != std::wstring::npos; at = low.find(L".exe", at + 1)) {
        const std::size_t end = at + 4;
        if (end == low.size() || low[end] == L' ' || low[end] == L'\t') {
            return Command{std::wstring(command.substr(0, end)), std::wstring(trim(command.substr(end)))};
        }
    }
    const std::size_t space = command.find_first_of(L" \t");
    return Command{std::wstring(command.substr(0, space)), space == std::wstring_view::npos ? std::wstring() : std::wstring(trim(command.substr(space)))};
}

} // namespace wincpp::settings
