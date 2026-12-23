#include "openwithcore.h"

#include <algorithm>

namespace wincpp::openwith {

namespace {

wchar_t low(wchar_t c) noexcept {
    return c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c + 32) : c;
}

bool same(std::wstring_view a, std::wstring_view b) noexcept {
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](wchar_t x, wchar_t y) { return low(x) == low(y); });
}

bool holds(std::wstring_view text, std::wstring_view part) noexcept {
    return std::search(text.begin(), text.end(), part.begin(), part.end(), [](wchar_t x, wchar_t y) { return low(x) == low(y); }) != text.end();
}

std::wstring_view scheme_of(std::wstring_view what) noexcept {
    const std::size_t colon = what.find(L':');
    if (colon == std::wstring_view::npos || colon < 2) {
        return {}; // none, or a drive's letter
    }
    const std::wstring_view scheme = what.substr(0, colon);
    const bool good = std::all_of(scheme.begin(), scheme.end(), [](wchar_t c) { return (low(c) >= L'a' && low(c) <= L'z') || (c >= L'0' && c <= L'9') || c == L'+' || c == L'-' || c == L'.'; });
    return good ? scheme : std::wstring_view();
}

} // namespace

std::wstring argument(std::wstring_view line) {
    const auto trim = [&line](std::wstring_view what) {
        while (!line.empty() && what.find(line.front()) != std::wstring_view::npos) {
            line.remove_prefix(1);
        }
        while (!line.empty() && what.find(line.back()) != std::wstring_view::npos) {
            line.remove_suffix(1);
        }
    };
    trim(L" \t");
    trim(L"\""); // no file's name has one
    return std::wstring(line);
}

bool is_link(std::wstring_view what) noexcept {
    return !scheme_of(what).empty();
}

bool dead_link(std::wstring_view what) noexcept {
    const std::wstring_view scheme = scheme_of(what);
    return same(scheme, L"ms-gamebar") || same(scheme, L"ms-gamingoverlay");
}

std::optional<std::wstring> extension_of(std::wstring_view path) {
    const std::size_t slash = path.find_last_of(L"\\/:");
    const std::wstring_view name = slash == std::wstring_view::npos ? path : path.substr(slash + 1);
    const std::size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring_view::npos || dot + 1 >= name.size() || name.size() - dot > 64 || name.find(L' ', dot) != std::wstring_view::npos) {
        return std::nullopt; // with a space in it Windows sees no extension either
    }
    return std::wstring(name.substr(dot));
}

std::wstring class_of(std::wstring_view extension) {
    return L"WinCpp.open" + std::wstring(extension);
}

std::wstring command_of(std::wstring_view program) {
    return L"\"" + std::wstring(program) + L"\" \"%1\"";
}

bool startable(std::wstring_view program) noexcept {
    return program.size() > 7 && program[1] == L':' && program[2] == L'\\' && same(program.substr(program.size() - 4), L".exe") && !holds(program, L"\\WindowsApps\\");
}

} // namespace wincpp::openwith
