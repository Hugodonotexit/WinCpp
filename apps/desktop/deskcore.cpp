#include "deskcore.h"

#include <algorithm>
#include <charconv>
#include <iterator>
#include <cstdint>
#include <cstdlib>
#include <cwctype>
#include <set>

#include <wincpp/utf16.h>

#include "filecore.h"

namespace wincpp::desktop {

namespace {

std::wstring lowered(std::wstring_view text) {
    std::wstring out(text);
    for (wchar_t& c : out) {
        c = static_cast<wchar_t>(std::towlower(c));
    }
    return out;
}

std::wstring extension(std::wstring_view file_name) {
    const std::size_t dot = file_name.rfind(L'.');
    return dot == std::wstring_view::npos || dot == 0 ? std::wstring() : lowered(file_name.substr(dot + 1));
}

} // namespace

bool is_shortcut(std::wstring_view file_name) {
    const std::wstring ext = extension(file_name);
    return ext == L"lnk" || ext == L"url" || ext == L"pif";
}

std::wstring label_of(std::wstring_view file_name) {
    return std::wstring(is_shortcut(file_name) ? file_name.substr(0, file_name.rfind(L'.')) : file_name);
}

std::vector<Icon> merge(std::vector<Icon> own, std::vector<Icon> shared) {
    own.insert(own.end(), std::make_move_iterator(shared.begin()), std::make_move_iterator(shared.end()));
    std::stable_sort(own.begin(), own.end(), [](const Icon& a, const Icon& b) { return files::compare_names(a.label, b.label) < 0; });
    return own;
}

std::string format_view(const View& view) {
    std::string out(kViewHead);
    out += std::string("size ") + (view.size == IconSize::little ? "small" : view.size == IconSize::big ? "large" : "medium") + "\n";
    out += std::string("sort ") + (view.sort == Sort::size ? "size" : view.sort == Sort::type ? "type" : view.sort == Sort::date ? "date" : "name") + "\n";
    out += std::string("icons ") + (view.icons ? "on" : "off") + "\n";
    return out;
}

std::optional<View> parse_view(std::string_view bytes) {
    if (!bytes.starts_with(kViewHead)) {
        return std::nullopt;
    }
    View view;
    bytes.remove_prefix(kViewHead.size());
    while (!bytes.empty()) {
        const std::size_t end = bytes.find('\n');
        std::string_view line = bytes.substr(0, end);
        bytes.remove_prefix(end == std::string_view::npos ? bytes.size() : end + 1);
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        if (line == "size small") {
            view.size = IconSize::little;
        } else if (line == "size medium") {
            view.size = IconSize::medium;
        } else if (line == "size large") {
            view.size = IconSize::big;
        } else if (line == "sort name") {
            view.sort = Sort::name;
        } else if (line == "sort size") {
            view.sort = Sort::size;
        } else if (line == "sort type") {
            view.sort = Sort::type;
        } else if (line == "sort date") {
            view.sort = Sort::date;
        } else if (line == "icons on" || line == "icons off") {
            view.icons = line == "icons on";
        }
    }
    return view;
}

Measures measures(IconSize size) noexcept {
    switch (size) {
    case IconSize::little:
        return {32, 84, 88};
    case IconSize::big:
        return {96, 132, 156};
    case IconSize::medium:
        break;
    }
    return {};
}

void sort(std::vector<Icon>& icons, Sort by) {
    switch (by) {
    case Sort::name:
        break;
    case Sort::size:
        std::stable_sort(icons.begin(), icons.end(), [](const Icon& a, const Icon& b) { return a.size < b.size; });
        break;
    case Sort::type:
        std::stable_sort(icons.begin(), icons.end(), [](const Icon& a, const Icon& b) {
            const auto kind = [](const Icon& icon) { return extension(std::wstring_view(icon.path).substr(icon.path.rfind(L'\\') + 1)); };
            return a.folder != b.folder ? a.folder : !a.folder && kind(a) < kind(b);
        });
        break;
    case Sort::date:
        std::stable_sort(icons.begin(), icons.end(), [](const Icon& a, const Icon& b) { return a.changed > b.changed; });
        break;
    }
}

Grid grid(int width, int height, int cell_w, int cell_h, int margin) noexcept {
    Grid g;
    g.cell_w = std::max(cell_w, 1);
    g.cell_h = std::max(cell_h, 1);
    g.margin = std::max(margin, 0);
    g.rows = std::max((height - 2 * g.margin) / g.cell_h, 1);
    g.columns = std::max((width - 2 * g.margin) / g.cell_w, 1);
    return g;
}

Spot spot_of(const Grid& grid, Cell cell) noexcept {
    return {grid.margin + cell.column * grid.cell_w, grid.margin + cell.row * grid.cell_h};
}

std::optional<Cell> cell_at(const Grid& grid, int x, int y) noexcept {
    if (x < grid.margin || y < grid.margin) {
        return std::nullopt;
    }
    const Cell cell{(x - grid.margin) / grid.cell_w, (y - grid.margin) / grid.cell_h};
    return cell.row < grid.rows && cell.column < grid.columns ? std::optional<Cell>(cell) : std::nullopt;
}

std::wstring place_key(std::wstring_view path) {
    return lowered(path);
}

std::string layout_key(std::span<const Grid> grids) {
    std::string out;
    for (const Grid& grid : grids) {
        out += (out.empty() ? "" : " ") + std::to_string(grid.columns) + 'x' + std::to_string(grid.rows);
    }
    return out;
}

namespace {

/// A key as layout_key writes it: digits, 'x' and single spaces. Anything else in the file is not taken.
bool is_layout_key(std::string_view key) {
    return !key.empty() && key.size() <= 200 && key.find_first_not_of("0123456789x ") == std::string_view::npos;
}

} // namespace

std::string format_places(const Layouts& layouts) {
    std::string out(kPlacesHead);
    std::size_t written = 0;
    for (const auto& [key, places] : layouts) {
        if (!is_layout_key(key) || places.empty()) {
            continue;
        }
        if (written++ >= kMaxLayouts) {
            break;
        }
        out += "screens " + key + '\n';
        std::size_t count = 0;
        for (const auto& [path, place] : places) {
            if (count >= kMaxPlaces) {
                break;
            }
            if (path.empty() || path.find_first_of(L"\t\r\n") != std::wstring::npos || place.screen < 0 || place.cell.column < 0 || place.cell.row < 0) {
                continue;
            }
            ++count;
            out += std::to_string(place.screen) + ' ' + std::to_string(place.cell.column) + ' ' + std::to_string(place.cell.row) + '\t' + to_utf8(path) + '\n';
        }
    }
    return out;
}

std::optional<Layouts> parse_places(std::string_view bytes) {
    if (!bytes.starts_with(kPlacesHead)) {
        return std::nullopt;
    }
    bytes.remove_prefix(kPlacesHead.size());
    Layouts out;
    Places* into = nullptr;
    while (!bytes.empty()) {
        const std::size_t end = bytes.find('\n');
        std::string_view line = bytes.substr(0, end);
        bytes.remove_prefix(end == std::string_view::npos ? bytes.size() : end + 1);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        constexpr std::string_view kScreens = "screens ";
        if (line.starts_with(kScreens)) {
            const std::string_view key = line.substr(kScreens.size());
            const bool known = out.contains(std::string(key));
            into = is_layout_key(key) && (known || out.size() < kMaxLayouts) ? &out[std::string(key)] : nullptr;
            continue;
        }
        const std::size_t tab = line.find('\t');
        if (into == nullptr || into->size() >= kMaxPlaces || tab == std::string_view::npos || tab + 1 >= line.size()) {
            continue;
        }
        // three numbers, one space between each
        int numbers[3] = {};
        const char* at = line.data();
        const char* const stop = line.data() + tab;
        bool good = true;
        for (int i = 0; i < 3 && good; ++i) {
            const auto read = std::from_chars(at, stop, numbers[i]);
            good = read.ec == std::errc() && numbers[i] >= 0 && numbers[i] <= 10000 && (i == 2 ? read.ptr == stop : read.ptr < stop && *read.ptr == ' ');
            at = read.ptr + 1;
        }
        // a path is text: no control characters, and bytes that are UTF-8 (found by the fuzzer: such a line was read
        // and then not written back)
        const std::string_view path = line.substr(tab + 1);
        good = good && std::none_of(path.begin(), path.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20; });
        if (const std::wstring wide = good ? to_wide(path) : std::wstring(); !wide.empty() && to_utf8(wide) == path) {
            (*into)[place_key(wide)] = Place{numbers[0], {numbers[1], numbers[2]}};
        }
    }
    std::erase_if(out, [](const auto& layout) { return layout.second.empty(); });
    return out;
}

void trim_layouts(Layouts& layouts, const std::string& keep) {
    std::erase_if(layouts, [](const auto& layout) { return layout.second.empty(); });
    for (auto it = layouts.begin(); layouts.size() > kMaxLayouts && it != layouts.end();) {
        it = it->first == keep ? std::next(it) : layouts.erase(it);
    }
}

std::vector<Place> arrange(const std::vector<Icon>& icons, const Places& places, std::span<const Grid> grids) {
    if (grids.empty()) {
        return {};
    }
    std::vector<Place> where(icons.size());
    std::vector<bool> placed(icons.size(), false);
    std::set<Place> taken;
    for (std::size_t i = 0; i < icons.size(); ++i) {
        const auto found = places.find(place_key(icons[i].path));
        if (found == places.end()) {
            continue;
        }
        const Place& wanted = found->second;
        if (wanted.screen < 0 || static_cast<std::size_t>(wanted.screen) >= grids.size()) {
            continue;
        }
        const Grid& grid = grids[static_cast<std::size_t>(wanted.screen)];
        if (wanted.cell.row >= 0 && wanted.cell.column >= 0 && wanted.cell.row < grid.rows && wanted.cell.column < grid.columns && taken.insert(wanted).second) {
            where[i] = wanted;
            placed[i] = true;
        }
    }
    Place next{0, {0, 0}};
    for (std::size_t i = 0; i < icons.size(); ++i) {
        if (placed[i]) {
            continue;
        }
        while (taken.contains(next)) {
            next.cell = next.cell.row + 1 < grids[0].rows ? Cell{next.cell.column, next.cell.row + 1} : Cell{next.cell.column + 1, 0};
        }
        where[i] = next;
        taken.insert(next);
    }
    return where;
}

int icon_on(const std::vector<Place>& where, Place place) noexcept {
    const auto found = std::find(where.begin(), where.end(), place);
    return found != where.end() ? static_cast<int>(found - where.begin()) : -1;
}

Places after_drop(const std::vector<Icon>& icons, const std::vector<Place>& where, std::size_t moved_icon, Place to) {
    Places out;
    if (icons.size() != where.size() || moved_icon >= icons.size()) {
        return out;
    }
    const int there = icon_on(where, to);
    for (std::size_t i = 0; i < icons.size(); ++i) {
        out[place_key(icons[i].path)] = i == moved_icon ? to : static_cast<int>(i) == there ? where[moved_icon] : where[i];
    }
    return out;
}

Places after_arrival(const std::vector<Icon>& icons, const Places& stood, std::span<const std::size_t> arrived, Place at, std::span<const Grid> grids) {
    Places out;
    std::set<Place> taken;
    for (std::size_t i = 0; i < icons.size(); ++i) {
        const auto place = stood.find(place_key(icons[i].path));
        if (place != stood.end() && std::find(arrived.begin(), arrived.end(), i) == arrived.end()) {
            out.insert(*place);
            taken.insert(place->second);
        }
    }
    if (at.screen < 0 || static_cast<std::size_t>(at.screen) >= grids.size()) {
        return out;
    }
    const Grid& grid = grids[static_cast<std::size_t>(at.screen)];
    const int cells = grid.rows * grid.columns;
    int next = std::clamp(at.cell.column, 0, grid.columns - 1) * grid.rows + std::clamp(at.cell.row, 0, grid.rows - 1), left = cells;
    for (const std::size_t i : arrived) {
        for (; left > 0 && i < icons.size(); --left) {
            const Place place{at.screen, {next / grid.rows, next % grid.rows}};
            next = (next + 1) % cells; // past the last column it goes on in the first
            if (taken.insert(place).second) {
                out[place_key(icons[i].path)] = place;
                --left;
                break;
            }
        }
    }
    return out;
}

void rename_place(Layouts& layouts, std::wstring_view from, std::wstring_view to) {
    for (auto& [screens, places] : layouts) {
        if (auto one = places.extract(place_key(from)); !one.empty()) {
            places[place_key(to)] = one.mapped();
        }
    }
}

int moved(const std::vector<Place>& where, int selected, Move move, int screen) noexcept {
    const bool has = selected >= 0 && static_cast<std::size_t>(selected) < where.size();
    if (has) {
        screen = where[static_cast<std::size_t>(selected)].screen;
    }
    if (!has || move == Move::first || move == Move::last) {
        int best = -1;
        for (std::size_t i = 0; i < where.size(); ++i) {
            if (where[i].screen != screen) {
                continue;
            }
            const bool later = best >= 0 && where[static_cast<std::size_t>(best)].cell < where[i].cell;
            if (best < 0 || (has && move == Move::last ? later : !later)) {
                best = static_cast<int>(i);
            }
        }
        return best;
    }
    const Cell from = where[static_cast<std::size_t>(selected)].cell;
    const bool vertical = move == Move::up || move == Move::down;
    int best = selected;
    std::int64_t best_cost = -1;
    for (std::size_t i = 0; i < where.size(); ++i) {
        const Cell cell = where[i].cell;
        const int along = move == Move::up ? from.row - cell.row : move == Move::down ? cell.row - from.row : move == Move::left ? from.column - cell.column : cell.column - from.column;
        const int off = vertical ? std::abs(cell.column - from.column) : std::abs(cell.row - from.row);
        if (where[i].screen != screen || along <= 0 || (vertical && off != 0)) {
            continue;
        }
        const std::int64_t cost = static_cast<std::int64_t>(along) * 100000 + off;
        if (best_cost < 0 || cost < best_cost) {
            best_cost = cost;
            best = static_cast<int>(i);
        }
    }
    return best;
}

Cover cover(int picture_w, int picture_h, int width, int height) noexcept {
    if (picture_w <= 0 || picture_h <= 0 || width <= 0 || height <= 0) {
        return {};
    }
    Cover c;
    // the side that needs the bigger scale decides; 64 bits: a wide picture times a wide screen passes 32
    if (static_cast<std::int64_t>(width) * picture_h >= static_cast<std::int64_t>(height) * picture_w) {
        c.w = width;
        c.h = static_cast<int>(std::max<std::int64_t>((static_cast<std::int64_t>(picture_h) * width + picture_w / 2) / picture_w, height));
    } else {
        c.h = height;
        c.w = static_cast<int>(std::max<std::int64_t>((static_cast<std::int64_t>(picture_w) * height + picture_h / 2) / picture_h, width));
    }
    c.x = (c.w - width) / 2;
    c.y = (c.h - height) / 2;
    return c;
}

ShellStep shell_step(bool taskbar_up, bool desktop_up, int seconds) noexcept {
    if (taskbar_up && desktop_up) {
        return ShellStep::take_over;
    }
    return seconds >= kShellWaitSeconds ? ShellStep::give_up : ShellStep::wait;
}

bool must_restore(bool explorer_is_shell, int missing_checks) noexcept {
    return !explorer_is_shell && missing_checks >= kMissingChecks;
}

std::wstring shell_program(std::wstring_view value) {
    const auto trim = [](std::wstring_view& text) {
        while (!text.empty() && (text.front() == L' ' || text.front() == L'\t')) {
            text.remove_prefix(1);
        }
        while (!text.empty() && (text.back() == L' ' || text.back() == L'\t')) {
            text.remove_suffix(1);
        }
    };
    trim(value);
    if (!value.empty() && value.front() == L'"') {
        value.remove_prefix(1);
        return std::wstring(value.substr(0, value.find(L'"')));
    }
    value = value.substr(0, value.find(L','));
    std::wstring lower(value);
    for (wchar_t& c : lower) {
        c = c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c + 32) : c;
    }
    if (const std::size_t exe = lower.find(L".exe"); exe != std::wstring::npos) {
        value = value.substr(0, exe + 4);
    } else {
        value = value.substr(0, value.find(L' '));
    }
    trim(value);
    return std::wstring(value);
}

bool signin_start(bool marked, std::optional<std::wstring_view> parent) noexcept {
    return !marked && (!parent || iequals(*parent, L"userinit.exe") || iequals(*parent, L"winlogon.exe"));
}

bool startup_off(std::span<const std::uint8_t> approved) noexcept {
    return !approved.empty() && (approved.front() & 1) != 0;
}

std::vector<StartEntry> startup_wanted(std::vector<StartEntry> entries, std::span<const std::wstring> off, std::vector<std::wstring>& seen) {
    std::vector<StartEntry> wanted;
    for (StartEntry& entry : entries) {
        const auto same = [](std::wstring_view a) { return [a](const std::wstring& b) { return iequals(a, b); }; };
        if (entry.command.empty() || std::any_of(off.begin(), off.end(), same(entry.name)) || std::any_of(seen.begin(), seen.end(), same(entry.command))) {
            continue;
        }
        seen.push_back(entry.command);
        wanted.push_back(std::move(entry));
    }
    return wanted;
}

bool may_restart(int restarts) noexcept {
    return restarts < kShellRestarts;
}

std::optional<unsigned long> guarded_process(std::wstring_view arguments) noexcept {
    constexpr std::wstring_view kGuard = L"--guard ";
    if (!arguments.starts_with(kGuard)) {
        return std::nullopt;
    }
    arguments.remove_prefix(kGuard.size());
    if (arguments.empty() || arguments.size() > 10) {
        return std::nullopt;
    }
    unsigned long long id = 0;
    for (const wchar_t c : arguments) {
        if (c < L'0' || c > L'9') {
            return std::nullopt;
        }
        id = id * 10 + static_cast<unsigned long long>(c - L'0');
    }
    return id > 0 && id <= 0xFFFFFFFFULL ? std::optional<unsigned long>(static_cast<unsigned long>(id)) : std::nullopt;
}

} // namespace wincpp::desktop
