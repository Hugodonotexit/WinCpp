#include "filecore.h"

#include <algorithm>

#include <wincpp/index.h>
#include <wincpp/mft.h>
#include <wincpp/utf16.h>

namespace wincpp::files {

namespace {

constexpr std::size_t kMaxHistory = 100;

std::wstring lower(std::wstring_view s) {
    return to_wide(index::lower(to_utf8(s)));
}

bool is_digit(wchar_t c) noexcept {
    return c >= L'0' && c <= L'9';
}

bool is_letter(wchar_t c) noexcept {
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
}

std::wstring_view trim(std::wstring_view s) {
    while (!s.empty() && (s.front() == L' ' || s.front() == L'\t' || s.front() == L'"')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\t' || s.back() == L'"')) {
        s.remove_suffix(1);
    }
    return s;
}

/// Where the root of `path` ends: 3 for "C:\...", the end of "\\server\share" for a share, 0 for anything else.
std::size_t root_length(std::wstring_view path) noexcept {
    if (path.size() >= 3 && is_letter(path[0]) && path[1] == L':' && path[2] == L'\\') {
        return 3;
    }
    if (path.starts_with(L"\\\\")) {
        const std::size_t server = path.find(L'\\', 2);
        if (server == std::wstring_view::npos || server == 2) {
            return 0;
        }
        const std::size_t share = path.find(L'\\', server + 1);
        const std::size_t end = share == std::wstring_view::npos ? path.size() : share;
        return end > server + 1 ? end : 0;
    }
    return 0;
}

} // namespace

int compare_names(std::wstring_view a, std::wstring_view b) noexcept {
    std::size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (is_digit(a[i]) && is_digit(b[j])) {
            std::size_t ai = i, bj = j;
            while (ai < a.size() && a[ai] == L'0') {
                ++ai;
            }
            while (bj < b.size() && b[bj] == L'0') {
                ++bj;
            }
            std::size_t ae = ai, be = bj;
            while (ae < a.size() && is_digit(a[ae])) {
                ++ae;
            }
            while (be < b.size() && is_digit(b[be])) {
                ++be;
            }
            if (ae - ai != be - bj) {
                return ae - ai < be - bj ? -1 : 1; // more digits: the bigger number
            }
            const int digits = a.substr(ai, ae - ai).compare(b.substr(bj, be - bj));
            if (digits != 0) {
                return digits < 0 ? -1 : 1;
            }
            i = ae;
            j = be;
            continue;
        }
        const wchar_t x = a[i] >= L'A' && a[i] <= L'Z' ? static_cast<wchar_t>(a[i] + 32) : a[i];
        const wchar_t y = b[j] >= L'A' && b[j] <= L'Z' ? static_cast<wchar_t>(b[j] + 32) : b[j];
        if (x != y) {
            return x < y ? -1 : 1;
        }
        ++i;
        ++j;
    }
    return i < a.size() ? 1 : j < b.size() ? -1 : 0;
}

void sort_entries(std::vector<Entry>& entries, SortBy by, bool descending) {
    std::stable_sort(entries.begin(), entries.end(), [by, descending](const Entry& a, const Entry& b) {
        if (a.folder != b.folder) {
            return a.folder; // folders stay on top in either direction
        }
        int order = 0;
        if (by == SortBy::date) {
            order = a.written < b.written ? -1 : a.written > b.written ? 1 : 0;
        } else if (by == SortBy::size) {
            order = a.size < b.size ? -1 : a.size > b.size ? 1 : 0;
        } else if (by == SortBy::type) {
            order = compare_names(extension_of(a.name), extension_of(b.name));
        }
        if (order == 0) {
            const int names = compare_names(a.name, b.name);
            return by == SortBy::name && descending ? names > 0 : names < 0; // ties of the other orders: by name, upwards
        }
        return descending ? order > 0 : order < 0;
    });
}

std::vector<std::size_t> visible(std::span<const Entry> entries, bool show_hidden, std::wstring_view filter) {
    const std::wstring wanted = lower(trim(filter));
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].hidden && !show_hidden) {
            continue;
        }
        if (!wanted.empty() && lower(entries[i].name).find(wanted) == std::wstring::npos) {
            continue;
        }
        out.push_back(i);
    }
    return out;
}

std::wstring extension_of(std::wstring_view name) {
    const std::size_t dot = name.rfind(L'.');
    if (dot == std::wstring_view::npos || dot == 0 || dot + 1 == name.size()) {
        return {};
    }
    return lower(name.substr(dot + 1));
}

std::optional<std::wstring> parent_of(std::wstring_view path) {
    if (path.empty()) {
        return std::nullopt;
    }
    const std::size_t root = root_length(path);
    if (root == 0 || path.size() <= root) {
        return std::wstring(kThisPc); // a drive, a share, or something odd: up is the list of drives
    }
    const std::size_t slash = path.find_last_of(L'\\');
    if (slash == std::wstring_view::npos || slash < root) {
        return std::wstring(path.substr(0, root));
    }
    return std::wstring(path.substr(0, slash));
}

std::wstring join(std::wstring_view folder, std::wstring_view name) {
    if (folder.empty()) {
        return std::wstring(name);
    }
    std::wstring out(folder);
    if (out.back() != L'\\') {
        out += L'\\';
    }
    out += name;
    return out;
}

std::wstring_view leaf_of(std::wstring_view path) noexcept {
    const std::size_t root = root_length(path);
    if (root == 0 || path.size() <= root) {
        return path;
    }
    const std::size_t slash = path.find_last_of(L'\\');
    return slash == std::wstring_view::npos ? path : path.substr(slash + 1);
}

std::optional<std::wstring> typed_path(std::wstring_view typed) {
    std::wstring path(trim(typed));
    std::replace(path.begin(), path.end(), L'/', L'\\');
    if (path.size() == 2 && is_letter(path[0]) && path[1] == L':') {
        path += L'\\';
    }
    const std::size_t root = root_length(path);
    if (root == 0) {
        return std::nullopt;
    }
    if (root == 3) {
        path[0] = path[0] >= L'a' ? static_cast<wchar_t>(path[0] - 32) : path[0];
    }
    while (path.size() > root && path.back() == L'\\') {
        path.pop_back();
    }
    // no doubled separators after the root, and nothing a name cannot hold
    if (path.find(L"\\\\", root == 3 ? 2 : root) != std::wstring::npos || path.find_first_of(L"*?\"<>|", root) != std::wstring::npos) {
        return std::nullopt;
    }
    return path;
}

std::optional<Text> name_problem(std::wstring_view name) {
    if (name.empty() || name.find_first_not_of(L" .") == std::wstring_view::npos) {
        return Text::fm_name_empty;
    }
    if (name.size() > 255) {
        return Text::fm_name_long;
    }
    if (name.find_first_of(L"\\/:*?\"<>|") != std::wstring_view::npos || std::any_of(name.begin(), name.end(), [](wchar_t c) { return c < 0x20; })) {
        return Text::fm_name_chars;
    }
    if (name.back() == L' ' || name.back() == L'.') {
        return Text::fm_name_end; // Windows drops these quietly, and the file ends up under another name
    }
    // the device names, with any extension: "con", "NUL.txt", "com1.log"
    const std::wstring stem = lower(name.substr(0, name.find(L'.')));
    for (const std::wstring_view device : {L"con", L"prn", L"aux", L"nul"}) {
        if (stem == device) {
            return Text::fm_name_reserved;
        }
    }
    if (stem.size() == 4 && (stem.starts_with(L"com") || stem.starts_with(L"lpt")) && stem[3] >= L'1' && stem[3] <= L'9') {
        return Text::fm_name_reserved;
    }
    return std::nullopt;
}

std::wstring free_name(std::wstring_view wanted, const std::function<bool(const std::wstring&)>& exists) {
    std::wstring name(wanted);
    if (!exists(name)) {
        return name;
    }
    const std::size_t dot = wanted.rfind(L'.');
    const bool has_extension = dot != std::wstring_view::npos && dot != 0;
    const std::wstring_view stem = has_extension ? wanted.substr(0, dot) : wanted, extension = has_extension ? wanted.substr(dot) : std::wstring_view();
    for (int n = 2; n < 10000; ++n) {
        name = std::wstring(stem) + L" (" + std::to_wstring(n) + L")" + std::wstring(extension);
        if (!exists(name)) {
            break;
        }
    }
    return name;
}

std::wstring size_text(const Entry& entry) {
    return entry.folder ? std::wstring() : mft::human_size(entry.size);
}

void History::go(std::wstring path) {
    if (path == now_) {
        return;
    }
    back_.push_back(std::move(now_));
    if (back_.size() > kMaxHistory) {
        back_.erase(back_.begin());
    }
    forward_.clear();
    now_ = std::move(path);
}

bool History::back() {
    if (back_.empty()) {
        return false;
    }
    forward_.push_back(std::move(now_));
    now_ = std::move(back_.back());
    back_.pop_back();
    return true;
}

bool History::forward() {
    if (forward_.empty()) {
        return false;
    }
    back_.push_back(std::move(now_));
    now_ = std::move(forward_.back());
    forward_.pop_back();
    return true;
}

} // namespace wincpp::files
