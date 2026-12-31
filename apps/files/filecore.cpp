#include "filecore.h"

#include <algorithm>
#include <set>
#include <cwctype>
#include <iterator>

#include <wincpp/index.h>
#include <wincpp/mft.h>
#include <wincpp/utf16.h>

namespace wincpp::files {

namespace {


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

namespace {

constexpr std::pair<View, std::string_view> kViewNames[] = {{View::huge, "huge"}, {View::large, "large"}, {View::medium, "medium"}, {View::small_icons, "small"}, {View::list, "list"}, {View::details, "details"}};
constexpr std::pair<SortBy, std::string_view> kSortNames[] = {{SortBy::name, "name"}, {SortBy::date, "date"}, {SortBy::type, "type"}, {SortBy::size, "size"}};

} // namespace

std::string_view view_name(View view) noexcept {
    for (const auto& [known, name] : kViewNames) {
        if (known == view) {
            return name;
        }
    }
    return {};
}

View view_from(std::string_view name) noexcept {
    for (const auto& [view, known] : kViewNames) {
        if (known == name) {
            return view;
        }
    }
    return View::details;
}

int picture_size(View view) noexcept {
    switch (view) {
    case View::huge: return 256;
    case View::large: return 96;
    case View::medium: return 48;
    default: return 16;
    }
}

View stepped(View view, bool larger) noexcept {
    const auto at = static_cast<std::size_t>(view);
    return larger ? kViews[at == 0 ? 0 : at - 1] : kViews[std::min(at + 1, std::size(kViews) - 1)];
}

std::vector<std::size_t> rows_in(const Area& box, std::size_t count, bool sideways, const std::function<Area(std::size_t)>& place) {
    const auto first = [&](auto&& reached) { // the first row for which it is true: it is for all after it
        std::size_t low = 0, high = count;
        while (low < high) {
            const std::size_t middle = low + (high - low) / 2;
            if (reached(place(middle))) {
                high = middle;
            } else {
                low = middle + 1;
            }
        }
        return low;
    };
    const std::size_t from = first([&](const Area& a) { return sideways ? a.right > box.left : a.bottom > box.top; });
    const std::size_t to = first([&](const Area& a) { return sideways ? a.left >= box.right : a.top >= box.bottom; });
    std::vector<std::size_t> out;
    for (std::size_t row = from; row < to; ++row) {
        const Area a = place(row);
        if (a.left < box.right && a.right > box.left && a.top < box.bottom && a.bottom > box.top) {
            out.push_back(row);
        }
    }
    return out;
}

std::vector<std::size_t> boxed(std::span<const std::size_t> before, std::span<const std::size_t> inside, bool turn) {
    std::vector<std::size_t> out;
    if (turn) {
        std::set_symmetric_difference(before.begin(), before.end(), inside.begin(), inside.end(), std::back_inserter(out));
    } else {
        std::set_union(before.begin(), before.end(), inside.begin(), inside.end(), std::back_inserter(out));
    }
    return out;
}

std::string_view sort_name(SortBy by) noexcept {
    for (const auto& [known, name] : kSortNames) {
        if (known == by) {
            return name;
        }
    }
    return {};
}

SortBy sort_from(std::string_view name) noexcept {
    for (const auto& [by, known] : kSortNames) {
        if (known == name) {
            return by;
        }
    }
    return SortBy::name;
}

std::vector<SortBy> columns_from(std::string_view names) {
    std::vector<SortBy> out = {SortBy::name};
    const std::string all = "," + std::string(names) + ",";
    for (const auto& [by, known] : kSortNames) {
        if (by != SortBy::name && all.find("," + std::string(known) + ",") != std::string::npos) {
            out.push_back(by);
        }
    }
    return out;
}

std::string column_names(std::span<const SortBy> columns) {
    std::string out;
    for (const SortBy by : columns) {
        if (by != SortBy::name) {
            out += (out.empty() ? "" : ",") + std::string(sort_name(by));
        }
    }
    return out;
}

std::size_t icon_step(std::size_t from, std::ptrdiff_t by, std::size_t count) noexcept {
    const auto to = static_cast<std::ptrdiff_t>(from) + by;
    return to >= 0 && to < static_cast<std::ptrdiff_t>(count) ? static_cast<std::size_t>(to) : from;
}

std::optional<std::size_t> starts_with(std::span<const std::wstring_view> names, std::wstring_view typed, std::size_t from) {
    const std::wstring wanted = lower(typed);
    for (std::size_t i = 0; i < names.size() && !wanted.empty(); ++i) {
        const std::size_t at = (from + i) % names.size();
        if (lower(names[at].substr(0, wanted.size())) == wanted) {
            return at;
        }
    }
    return std::nullopt;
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

std::optional<std::vector<std::wstring>> parse_bookmarks(std::string_view text) {
    std::vector<std::wstring> out;
    bool first = true;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
            line.remove_suffix(1);
        }
        if (line.empty()) {
            continue;
        }
        if (first) {
            if (line != kBookmarksHead) {
                return std::nullopt;
            }
            first = false;
            continue;
        }
        add_bookmark(out, to_wide(line)); // a line that is no folder is skipped: the user may have edited the file
    }
    return first ? std::nullopt : std::optional<std::vector<std::wstring>>(std::move(out));
}

std::string format_bookmarks(const std::vector<std::wstring>& folders) {
    std::string out = std::string(kBookmarksHead) + "\n";
    for (const std::wstring& one : folders) {
        out += to_utf8(one) + "\n";
    }
    return out;
}

bool add_bookmark(std::vector<std::wstring>& folders, std::wstring_view folder) {
    const auto path = typed_path(folder);
    if (!path || folders.size() >= kMaxBookmarks || std::any_of(folders.begin(), folders.end(), [&path](const std::wstring& one) { return same_folder(one, *path); })) {
        return false;
    }
    folders.push_back(*path);
    return true;
}

bool drop_stays(std::span<const std::wstring> paths, std::wstring_view folder) {
    if (paths.empty()) {
        return false;
    }
    if (std::any_of(paths.begin(), paths.end(), [folder](const std::wstring& one) { return same_folder(one, folder); })) {
        return true;
    }
    return std::all_of(paths.begin(), paths.end(), [folder](const std::wstring& one) {
        const auto home = parent_of(one);
        return home && !home->empty() && same_folder(*home, folder);
    });
}

PasteSort sort_paste(std::span<const std::wstring> paths, std::wstring_view folder, bool cut, const std::function<bool(const std::wstring& path, const std::wstring& name)>& clashes) {
    PasteSort out;
    for (const std::wstring& path : paths) {
        if (const auto home = parent_of(path); home && !home->empty() && same_folder(*home, folder)) {
            if (!cut) {
                out.free.push_back(path);
            }
            continue;
        }
        const std::wstring name(leaf_of(path));
        // of two with one name only the first may take the place: the second would write over the first
        const bool second = std::any_of(out.taken.begin(), out.taken.end(), [&name](const std::wstring& one) { return iequals(leaf_of(one), name); });
        (!second && clashes(path, name) ? out.taken : out.free).push_back(path);
    }
    return out;
}

std::vector<std::wstring> arrivals(std::span<const Entry> before, std::span<const Entry> now, std::span<const std::wstring> awaited, bool any) {
    const auto lower = [](std::wstring_view name) {
        std::wstring out(name);
        for (wchar_t& c : out) {
            c = static_cast<wchar_t>(std::towlower(c));
        }
        return out;
    };
    std::set<std::wstring> known, wanted;
    for (const Entry& one : before) {
        known.insert(lower(one.name));
    }
    for (const std::wstring& name : awaited) {
        wanted.insert(lower(name));
    }
    std::vector<std::wstring> out;
    for (const Entry& one : now) {
        if (const std::wstring name = lower(one.name); !known.contains(name) && (any || wanted.contains(name))) {
            out.push_back(one.name);
        }
    }
    return out;
}

bool remove_bookmark(std::vector<std::wstring>& folders, std::wstring_view folder) {
    return std::erase_if(folders, [folder](const std::wstring& one) { return same_folder(one, folder); }) != 0;
}

std::wstring drive_title(std::wstring_view root, std::wstring_view label, std::wstring_view unnamed) {
    while (!root.empty() && root.back() == L'\\') {
        root.remove_suffix(1);
    }
    return std::wstring(label.empty() ? unnamed : label) + L" (" + std::wstring(root) + L")";
}

double used_share(std::uint64_t total, std::uint64_t free_bytes) noexcept {
    return total == 0 || free_bytes >= total ? 0.0 : static_cast<double>(total - free_bytes) / static_cast<double>(total);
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

} // namespace wincpp::files

namespace wincpp::files {

std::wstring tab_label(std::wstring_view path, std::wstring_view this_pc) {
    if (path.empty()) {
        return std::wstring(this_pc);
    }
    const std::wstring_view leaf = leaf_of(path);
    return std::wstring(leaf.empty() ? path : leaf);
}

std::size_t after_close(std::size_t active, std::size_t closed, std::size_t count) noexcept {
    if (count <= 1) {
        return 0;
    }
    const std::size_t left = count - 1;
    const std::size_t now = active > closed ? active - 1 : active;
    return now >= left ? left - 1 : now;
}

} // namespace wincpp::files

namespace wincpp::files {

std::size_t tab_at(int x, int width, std::size_t count) noexcept {
    if (count == 0 || width <= 0 || x < 0) {
        return 0;
    }
    return std::min(static_cast<std::size_t>(x / width), count - 1);
}

std::size_t after_move(std::size_t active, std::size_t from, std::size_t to) noexcept {
    if (active == from) {
        return to;
    }
    if (from < active && to >= active) {
        return active - 1;
    }
    if (from > active && to <= active) {
        return active + 1;
    }
    return active;
}

bool same_folder(std::wstring_view a, std::wstring_view b) noexcept {
    const auto bare = [](std::wstring_view s) {
        while (!s.empty() && s.back() == L'\\') {
            s.remove_suffix(1);
        }
        return s;
    };
    a = bare(a);
    b = bare(b);
    const auto low = [](wchar_t c) { return c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c + 32) : c; };
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [&low](wchar_t x, wchar_t y) { return low(x) == low(y); });
}

std::vector<std::wstring> chain(std::wstring_view path) {
    std::vector<std::wstring> out{std::wstring(path)};
    while (out.size() < 200) {
        auto above = parent_of(out.back());
        if (!above) {
            break;
        }
        out.push_back(std::move(*above));
    }
    std::reverse(out.begin(), out.end());
    return out;
}

bool own_icon(std::wstring_view extension) noexcept {
    for (const std::wstring_view one : {L"exe", L"lnk", L"ico", L"url", L"scr", L"cur", L"ani", L"appref-ms"}) {
        if (extension == one) {
            return true;
        }
    }
    return false;
}

} // namespace wincpp::files

namespace wincpp::files {

bool can_undo(std::span<const Done> step) noexcept {
    return std::none_of(step.begin(), step.end(), [](const Done& done) { return done.kind == Done::Kind::removed; }) &&
           std::any_of(step.begin(), step.end(), [](const Done& done) { return done.kind != Done::Kind::overwrote; });
}

std::vector<Back> undo_of(std::span<const Done> step) {
    std::vector<Back> out;
    if (!can_undo(step)) {
        return out;
    }
    for (auto done = step.rbegin(); done != step.rend(); ++done) {
        if (done->to.empty()) {
            continue;
        }
        switch (done->kind) {
        case Done::Kind::renamed: {
            const std::size_t slash = done->from.find_last_of(L"\\/");
            const std::wstring old_name = slash == std::wstring::npos ? done->from : done->from.substr(slash + 1);
            if (!old_name.empty()) {
                out.push_back({Back::Kind::rename, done->to, old_name});
            }
            break;
        }
        case Done::Kind::moved:
            if (const auto home = parent_of(done->from); home && !home->empty()) {
                out.push_back({Back::Kind::move, done->to, *home});
            }
            break;
        case Done::Kind::made:
        case Done::Kind::copied:
            out.push_back({Back::Kind::remove, done->to, {}});
            break;
        default:
            break;
        }
    }
    return out;
}

std::wstring stem_of(std::wstring_view name) {
    const std::size_t dot = name.rfind(L'.');
    return std::wstring(dot == std::wstring_view::npos || dot == 0 ? name : name.substr(0, dot));
}

std::wstring zip_stem(std::span<const std::wstring> names, std::wstring_view folder) {
    if (names.size() == 1) {
        return stem_of(names.front());
    }
    while (!folder.empty() && (folder.back() == L'\\' || folder.back() == L'/')) {
        folder.remove_suffix(1);
    }
    const std::size_t slash = folder.find_last_of(L"\\/");
    std::wstring name(slash == std::wstring_view::npos ? folder : folder.substr(slash + 1));
    // a drive ("C:") has no name a file could take
    return name.empty() || name.back() == L':' ? std::wstring(L"Archive") : name;
}

std::wstring quoted(std::wstring_view argument) {
    std::wstring out = L"\"";
    std::size_t slashes = 0;
    for (const wchar_t c : argument) {
        if (c == L'"') {
            out.append(slashes + 1, L'\\'); // the backslashes before a quote count double, and the quote needs one
            slashes = 0;
        } else {
            slashes = c == L'\\' ? slashes + 1 : 0;
        }
        out += c;
    }
    out.append(slashes, L'\\'); // those before the closing quote, too: "C:\" would swallow it
    out += L'"';
    return out;
}

} // namespace wincpp::files
