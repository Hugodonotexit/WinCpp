#include "setmodel.h"

#include <algorithm>
#include <cwchar>
#include <iterator>
#include <utility>

#include <windows.h> // comparing texts as the user's language does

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

constexpr int kGap = 4; // between two rows

struct Area {
    Page page;
    std::span<const Page> pages;
};
constexpr Page kSystem[] = {Page::display, Page::sound, Page::notify, Page::power, Page::storage, Page::multitask, Page::recovery, Page::about}, kDevices[] = {Page::bluetooth, Page::mouse, Page::keyboard, Page::printers},
    kNetwork[] = {Page::wifi}, kLooks[] = {Page::taskbar, Page::menu}, kPrograms[] = {Page::apps, Page::add, Page::defaults, Page::startup, Page::extensions}, kPrivate[] = {Page::security};
constexpr Area kAreas[] = {{Page::system, kSystem}, {Page::devices, kDevices}, {Page::network, kNetwork}, {Page::personalization, kLooks}, {Page::programs, kPrograms}, {Page::privacy, kPrivate}};

/// "Definitions - KB2267602 (Version 1.421.123.0) - Current" without the bracket that holds a version.
std::wstring without_version(std::wstring_view title) {
    for (std::size_t open = title.find(L'('); open != std::wstring_view::npos; open = title.find(L'(', open + 1)) {
        const std::size_t close = title.find(L')', open);
        if (close == std::wstring_view::npos) {
            break;
        }
        const std::wstring_view inside = title.substr(open, close - open);
        if (std::ranges::count(inside, L'.') < 2 || std::ranges::none_of(inside, [](wchar_t c) { return c >= L'0' && c <= L'9'; })) {
            continue;
        }
        std::wstring_view before = title.substr(0, open);
        while (!before.empty() && before.back() == L' ') {
            before.remove_suffix(1);
        }
        return std::wstring(before) + std::wstring(title.substr(close + 1));
    }
    return std::wstring(title);
}

} // namespace

std::span<const Page> pages_in(Page area) noexcept {
    for (const Area& one : kAreas) {
        if (one.page == area) {
            return one.pages;
        }
    }
    return {};
}

Page area_of(Page page) noexcept {
    for (const Area& one : kAreas) {
        if (std::find(one.pages.begin(), one.pages.end(), page) != one.pages.end()) {
            return one.page;
        }
    }
    return page;
}

bool wants_home(std::wstring_view argument) noexcept {
    return std::all_of(argument.begin(), argument.end(), [](wchar_t c) { return c == L' ' || c == L'\t' || c == L'"'; });
}

std::size_t home_columns(int width) noexcept {
    const int fit = (width - 2 * kHomeMargin + kHomeGap) / (190 + kHomeGap); // a tile is at least 190 wide
    return static_cast<std::size_t>(std::clamp(fit, 1, 4));
}

std::vector<Row> with_title(std::vector<Row> rows, std::wstring_view title) {
    if (rows.empty() || rows.front().kind != RowKind::header || rows.front().label != title) {
        Row head;
        head.kind = RowKind::header;
        head.label = std::wstring(title);
        rows.insert(rows.begin(), std::move(head));
    }
    rows.front().title = true;
    rows.front().below = rows.size() > 1 && rows[1].kind != RowKind::header ? 12 : 0; // a header brings its own room
    return rows;
}

std::vector<Row> with_groups(std::vector<Row> rows, std::vector<Row> more) {
    const auto is_header = [](const Row& row) { return row.kind == RowKind::header; };
    std::ptrdiff_t at = std::find_if(rows.begin(), rows.end(), is_header) - rows.begin(); // rows without a header of their own go to the first group
    for (at = at < std::ssize(rows) ? std::find_if(rows.begin() + at + 1, rows.end(), is_header) - rows.begin() : at; Row& row : more) {
        if (is_header(row)) {
            const auto known = std::find_if(rows.begin(), rows.end(), [&](const Row& one) { return is_header(one) && one.label == row.label; });
            if (known != rows.end()) {
                at = std::find_if(known + 1, rows.end(), is_header) - rows.begin();
                continue;
            }
            at = std::ssize(rows);
        }
        rows.insert(rows.begin() + at, std::move(row));
        ++at;
    }
    return rows;
}

std::wstring update_title(std::wstring_view title) {
    constexpr std::size_t kId = 12; // the length of a Store product id
    if (title.size() <= kId + 1 || title[kId] != L'-') {
        return std::wstring(title);
    }
    const std::wstring_view id = title.substr(0, kId);
    const auto digit = [](wchar_t c) { return c >= L'0' && c <= L'9'; };
    if (!std::ranges::all_of(id, [&](wchar_t c) { return digit(c) || (c >= L'A' && c <= L'Z'); }) || std::ranges::none_of(id, digit)) {
        return std::wstring(title);
    }
    const std::wstring_view rest = title.substr(kId + 1);
    const std::size_t dot = rest.find(L'.'); // the publisher stands before it
    return std::wstring(dot == std::wstring_view::npos || dot + 1 == rest.size() ? rest : rest.substr(dot + 1));
}

std::vector<PastUpdate> fold_updates(const std::vector<PastUpdate>& updates, std::size_t most) {
    struct Kept {
        std::wstring bare; // the title without its version
        PastUpdate update;
    };
    std::vector<Kept> kept;
    for (const PastUpdate& one : updates) {
        PastUpdate now{update_title(one.title), one.date, one.ok, one.times};
        std::wstring bare = without_version(now.title);
        const auto same = std::ranges::find_if(kept, [&](const Kept& k) { return k.update.ok == now.ok && k.bare == bare; });
        if (same == kept.end()) {
            kept.push_back({std::move(bare), std::move(now)});
        } else {
            same->update.times += now.times;
            same->update.title = same->bare;
        }
    }
    std::vector<PastUpdate> out;
    for (Kept& k : kept) {
        if (out.size() == most) {
            break;
        }
        out.push_back(std::move(k.update));
    }
    return out;
}

std::vector<TileBox> home_layout(std::size_t count, int width, int top) {
    const auto columns = static_cast<int>(home_columns(width));
    const int tile = std::max((width - 2 * kHomeMargin - (columns - 1) * kHomeGap) / columns, 40);
    std::vector<TileBox> out;
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const int column = static_cast<int>(i) % columns, row = static_cast<int>(i) / columns;
        out.push_back({kHomeMargin + column * (tile + kHomeGap), top + row * (kHomeTileHeight + kHomeGap), tile, kHomeTileHeight});
    }
    return out;
}

HomePlan home_plan(std::size_t facts, std::size_t tiles, int width, int height) {
    const int columns = home_columns(width) >= 4 ? 4 : 2; // never three and one
    const int fact = (width - 2 * kHomeMargin - (columns - 1) * kHomeGap) / columns;
    HomePlan out;
    if (facts != 0 && home_columns(width) > 1) {
        const int rows = (static_cast<int>(facts) + columns - 1) / columns;
        std::vector<TileBox> under = home_layout(tiles, width, kHomeTop + rows * (kHomeFactHeight + kHomeGap));
        if (under.empty() || under.back().y + under.back().h <= height) {
            for (int i = 0; i < static_cast<int>(facts); ++i) {
                out.facts.push_back({kHomeMargin + i % columns * (fact + kHomeGap), kHomeTop + i / columns * (kHomeFactHeight + kHomeGap), fact, kHomeFactHeight});
            }
            out.tiles = std::move(under);
            return out;
        }
    }
    out.tiles = home_layout(tiles, width);
    return out;
}

std::optional<std::size_t> home_at(std::span<const TileBox> boxes, int x, int y) noexcept {
    for (std::size_t i = 0; i < boxes.size(); ++i) {
        const TileBox& b = boxes[i];
        if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) {
            return i;
        }
    }
    return std::nullopt;
}

std::optional<std::size_t> home_move(std::optional<std::size_t> from, HomeKey key, std::size_t columns, std::size_t count) noexcept {
    if (count == 0 || columns == 0) {
        return std::nullopt;
    }
    if (!from || *from >= count) {
        return std::size_t{0};
    }
    const std::size_t at = *from;
    switch (key) {
    case HomeKey::left: return at % columns != 0 ? at - 1 : at;
    case HomeKey::right: return at % columns != columns - 1 && at + 1 < count ? at + 1 : at;
    case HomeKey::up: return at >= columns ? at - columns : at;
    case HomeKey::down: return at + columns < count ? at + columns : at;
    }
    return at;
}

Page page_for(std::wstring_view argument) {
    std::wstring a = lower_ascii(argument);
    while (!a.empty() && (a.front() == L' ' || a.front() == L'"' || a.front() == L'-' || a.front() == L'/')) {
        a.erase(a.begin());
    }
    while (!a.empty() && (a.back() == L' ' || a.back() == L'"')) {
        a.pop_back();
    }
    constexpr std::wstring_view kScheme = L"ms-settings:";
    if (a.starts_with(kScheme)) {
        a.erase(0, kScheme.size());
    }
    // the start of the name decides: Windows has dozens of addresses per area ("personalization-colors", "appsfeatures-app")
    static constexpr std::pair<std::wstring_view, Page> kNames[] = {{L"taskbar", Page::taskbar}, {L"personalization-taskbar", Page::taskbar}, {L"menu", Page::menu}, {L"contextmenu", Page::menu}, {L"windowsupdate", Page::update}, {L"update", Page::update}, {L"windowsdefender", Page::security}, {L"security", Page::security}, {L"display", Page::display}, {L"screenrotation", Page::display}, {L"bluetooth", Page::bluetooth}, {L"connecteddevices", Page::bluetooth}, {L"network-airplanemode", Page::bluetooth}, {L"network-wifi", Page::wifi}, {L"wifi", Page::wifi}, {L"wi-fi", Page::wifi}, {L"network", Page::network}, {L"sound", Page::sound}, {L"apps-volume", Page::sound}, {L"audio", Page::sound},
        {L"notifications", Page::notify}, {L"quiethours", Page::notify}, {L"notify", Page::notify}, {L"multitask", Page::multitask}, {L"clipboard", Page::multitask}, {L"recovery", Page::recovery}, {L"backup", Page::recovery}, {L"mouse", Page::mouse}, {L"devices-touchpad", Page::mouse}, {L"touchpad", Page::mouse},
        {L"typing", Page::keyboard}, {L"devicestyping", Page::keyboard}, {L"devices-typing", Page::keyboard}, {L"printers", Page::printers}, {L"autoplay", Page::printers}, {L"usb", Page::printers}, {L"devices", Page::devices},
        {L"power", Page::power}, {L"battery", Page::power}, {L"storage", Page::storage}, {L"disksandvolumes", Page::storage}, {L"savelocations", Page::storage}, {L"lockscreen", Page::personalization}, {L"personalization", Page::personalization}, {L"colors", Page::personalization},
        {L"themes", Page::personalization}, {L"look", Page::personalization}, {L"startup", Page::startup}, {L"extensions", Page::extensions}, {L"defaultapps", Page::defaults}, {L"defaults", Page::defaults}, {L"addapps", Page::add}, {L"appsfeatures", Page::apps}, {L"apps", Page::apps}, {L"optionalfeatures", Page::programs}, {L"programs", Page::programs},
        {L"yourinfo", Page::accounts}, {L"accounts", Page::accounts}, {L"signinoptions", Page::accounts}, {L"emailandaccounts", Page::accounts}, {L"otherusers", Page::accounts}, {L"family", Page::accounts}, {L"sync", Page::accounts}, {L"gaming", Page::gaming}, {L"easeofaccess", Page::access}, {L"accessibility", Page::access}, {L"access", Page::access}, {L"privacy", Page::privacy},
        {L"time", Page::time}, {L"dateandtime", Page::time}, {L"regionlanguage", Page::time}, {L"regionformatting", Page::time}, {L"region", Page::time}, {L"language", Page::time}, {L"keyboard-advanced", Page::time}, {L"keyboard", Page::keyboard},
        {L"about", Page::about}, {L"system", Page::system}};
    for (const auto& [name, page] : kNames) {
        if (a.starts_with(name)) {
            return page;
        }
    }
    return Page::personalization;
}

std::vector<std::size_t> find_settings(std::span<const Setting> all, std::wstring_view typed) {
    const auto place_in = [](std::wstring_view text, std::wstring_view word, DWORD how) {
        return !text.empty() && FindNLSStringEx(LOCALE_NAME_USER_DEFAULT, how | LINGUISTIC_IGNORECASE | LINGUISTIC_IGNOREDIACRITIC, text.data(), static_cast<int>(text.size()),
                                    word.data(), static_cast<int>(word.size()), nullptr, nullptr, nullptr, 0) >= 0;
    };
    std::vector<std::wstring_view> words;
    for (std::size_t at = 0; (at = typed.find_first_not_of(L" \t", at)) != std::wstring_view::npos;) {
        const std::size_t end = std::min(typed.find_first_of(L" \t", at), typed.size());
        words.push_back(typed.substr(at, end - at));
        at = end;
    }
    std::vector<std::size_t> ranks[3];
    if (words.empty()) {
        return {};
    }
    for (std::size_t i = 0; i < all.size(); ++i) {
        const auto in_name = [&](std::wstring_view word) { return place_in(all[i].name, word, FIND_FROMSTART); };
        if (place_in(all[i].name, words.front(), FIND_STARTSWITH) && std::all_of(words.begin(), words.end(), in_name)) {
            ranks[0].push_back(i);
        } else if (std::all_of(words.begin(), words.end(), in_name)) {
            ranks[1].push_back(i);
        } else if (std::all_of(words.begin(), words.end(), [&](std::wstring_view word) { return in_name(word) || place_in(all[i].place, word, FIND_FROMSTART); })) {
            ranks[2].push_back(i);
        }
    }
    std::vector<std::size_t> out;
    for (const std::vector<std::size_t>& rank : ranks) {
        out.insert(out.end(), rank.begin(), rank.end());
    }
    return out;
}

float slider_level(int x, int left, int right) noexcept {
    if (right <= left) {
        return 0;
    }
    return std::clamp(static_cast<float>(x - left) / static_cast<float>(right - left), 0.0F, 1.0F);
}

BatteryInfo battery_info(unsigned ac_line, unsigned flag, unsigned percent) noexcept {
    if ((flag & 128U) != 0 || flag == 255 || percent > 100) { // "no system battery", "unknown"
        return {};
    }
    return {ac_line == 1 ? Battery::plugged_in : Battery::on_battery, static_cast<int>(percent)};
}

std::optional<std::size_t> timeout_index(std::uint32_t seconds) noexcept {
    for (std::size_t i = 0; i < std::size(kTimeouts); ++i) {
        if (kTimeouts[i] == seconds) {
            return i;
        }
    }
    return std::nullopt;
}

Duration duration_of(std::uint32_t seconds) noexcept {
    if (seconds == 0) {
        return {};
    }
    return seconds >= 3600 ? Duration{seconds / 3600, true} : Duration{std::max<std::uint32_t>(seconds / 60, 1), false};
}

std::wstring format_size(std::uint64_t bytes, wchar_t point) {
    constexpr double kGb = 1024.0 * 1024.0 * 1024.0;
    const auto value = static_cast<double>(bytes);
    wchar_t text[48] = {};
    if (value >= 1024.0 * kGb) {
        swprintf_s(text, L"%.2f TB", value / (1024.0 * kGb));
    } else if (value >= kGb) {
        swprintf_s(text, L"%.1f GB", value / kGb);
    } else {
        swprintf_s(text, L"%.0f MB", value / (1024.0 * 1024.0));
    }
    std::wstring out = text;
    std::replace(out.begin(), out.end(), L'.', point);
    return out;
}

bool temp_file_is_old(std::uint64_t written, std::uint64_t now) noexcept {
    constexpr std::uint64_t kDay = 24ULL * 3600 * 10'000'000;
    return written < now && now - written > kDay; // a time in the future is a wrong clock, not an old file
}

bool toggle_on(std::optional<std::uint32_t> stored, std::uint32_t on_when, std::uint32_t fallback) noexcept {
    return stored.value_or(fallback) == on_when;
}

std::uint32_t toggle_value(bool on, std::uint32_t on_when) noexcept {
    return on ? on_when : (on_when == 0 ? 1U : 0U);
}

int row_height(const Row& row) noexcept {
    return row.height != 0 ? row.height : row.kind == RowKind::header ? 40 : 48;
}

std::vector<Row> as_cards(std::vector<Row> rows) {
    // a fact without a picture or a bar is one line of a card that holds its neighbours too
    const auto plain = [](const Row& row) { return row.kind == RowKind::info && !row.fill && row.icon == nullptr && row.picture == 0 && row.hint.empty(); };
    for (std::size_t i = 0; i < rows.size(); ++i) {
        Row& row = rows[i];
        if (row.kind == RowKind::header) {
            continue;
        }
        if (row.hint.empty() && !row.combo && (row.kind == RowKind::action || (row.kind == RowKind::choice && row.picture != 0))) {
            row.hint = std::exchange(row.value, {});
        }
        if (!plain(row)) {
            row.height = 68;
        } else if (i + 1 < rows.size() && plain(rows[i + 1])) {
            row.joins_below = rows[i + 1].joins_above = true;
            row.below = -kGap;
        }
    }
    return rows;
}

std::pair<int, int> cards_span(int width) noexcept {
    const int used = std::clamp(width - 48, 0, 1000), left = std::max((width - used) / 2, 24);
    return {left, left + used};
}

int content_height(std::span<const Row> rows) noexcept {
    int height = 0;
    for (const Row& row : rows) {
        height += row_height(row) + kGap + row.below;
    }
    return height;
}

int clamp_scroll(int scroll, int content, int view) noexcept {
    return std::clamp(scroll, 0, std::max(content - view, 0));
}

int row_top(std::span<const Row> rows, std::size_t index) noexcept {
    int top = 0;
    for (std::size_t i = 0; i < index && i < rows.size(); ++i) {
        top += row_height(rows[i]) + kGap + rows[i].below;
    }
    return top;
}

std::optional<std::size_t> row_again(std::span<const Row> before, std::size_t index, std::span<const Row> after) noexcept {
    if (index >= before.size()) {
        return std::nullopt;
    }
    const auto group = [](std::span<const Row> rows, std::size_t i) { // the header over a row
        while (i > 0 && rows[i].kind != RowKind::header) {
            --i;
        }
        return rows[i].kind == RowKind::header ? std::wstring_view(rows[i].label) : std::wstring_view();
    };
    const Row& row = before[index];
    const std::wstring_view its = group(before, index);
    const auto named = [&](const Row& other) { return other.kind == row.kind && other.label == row.label; };
    const auto equal = [&](const Row& other) { return named(other) && other.value == row.value && other.hint == row.hint; };
    // a header that counts its rows reads differently now: then the group says nothing
    const bool kept = std::any_of(after.begin(), after.end(), [&](const Row& other) { return other.kind == RowKind::header && other.label == its; });
    const auto here = [&](std::size_t i) { return !kept || group(after, i) == its; };
    if (index < after.size() && equal(after[index]) && here(index)) {
        return index;
    }
    std::optional<std::size_t> found;
    std::size_t names = 0;
    for (std::size_t i = 0; i < after.size(); ++i) {
        if (named(after[i]) && here(i)) {
            if (equal(after[i])) {
                return i;
            }
            found = i;
            ++names;
        }
    }
    if (names == 1) {
        return found; // only what it says has changed
    }
    // several of that name, each saying something new: the place decides, when the list is as long as it was
    return names != 0 && before.size() == after.size() && named(after[index]) && here(index) ? std::optional(index) : std::nullopt;
}

int scroll_again(std::span<const Row> before, int scroll, std::span<const Row> after) noexcept {
    if (scroll <= 0) {
        return 0;
    }
    for (std::size_t i = 0; i < before.size(); ++i) {
        const int top = row_top(before, i);
        if (top + row_height(before[i]) > scroll) {
            if (const auto now = row_again(before, i, after)) {
                return scroll + row_top(after, *now) - top;
            }
        }
    }
    return scroll;
}

std::optional<std::size_t> row_at(std::span<const Row> rows, int y) noexcept {
    int top = 0;
    for (std::size_t i = 0; i < rows.size() && y >= top; ++i) {
        const int height = row_height(rows[i]);
        if (y < top + height) {
            return i;
        }
        top += height + kGap + rows[i].below;
    }
    return std::nullopt;
}

std::optional<std::size_t> next_clickable(std::span<const Row> rows, std::optional<std::size_t> from, int direction) noexcept {
    const auto count = static_cast<std::ptrdiff_t>(rows.size());
    std::ptrdiff_t i = from ? static_cast<std::ptrdiff_t>(*from) + (direction >= 0 ? 1 : -1) : (direction >= 0 ? 0 : count - 1);
    for (; i >= 0 && i < count; i += direction >= 0 ? 1 : -1) {
        if (clickable(rows[static_cast<std::size_t>(i)])) {
            return static_cast<std::size_t>(i);
        }
    }
    return from;
}

} // namespace wincpp::settings
