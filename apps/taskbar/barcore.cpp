#include "barcore.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <cwctype>
#include <numeric>
#include <utility>

#include <windows.h>

#include <wincpp/utf16.h>

namespace wincpp::taskbar {

bool has_button(const WindowFacts& w) {
    if (!w.visible || w.cloaked || !w.has_title || w.no_activate) {
        return false;
    }
    static constexpr std::array<std::wstring_view, 7> kShell = {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd", L"WinCppTaskbar",
        L"Windows.UI.Core.CoreWindow", L"XamlExplorerHostIslandWindow"};
    if (std::find(kShell.begin(), kShell.end(), w.class_name) != kShell.end()) {
        return false;
    }
    return w.app_window || (!w.owned && !w.tool_window);
}

Layout lay_out(int width, int count, int start, int clock, int gap, int min_button, int max_button) noexcept {
    Layout out;
    out.start = start;
    out.clock = clock;
    out.start_at = gap;
    out.first = gap + start + gap;
    const int room = width - out.first - clock - gap;
    if (count <= 0 || room < min_button || min_button <= 0) {
        return out;
    }
    const int each = (room + gap) / count - gap; // n buttons and n-1 gaps fill the room
    out.button = std::clamp(each, min_button, std::max(min_button, max_button));
    out.shown = std::min(count, (room + gap) / (out.button + gap));
    return out;
}

Layout centred(Layout layout, int width, int gap) noexcept {
    const int all = layout.start + layout.shown * (layout.button + gap);
    const int last = width - gap - layout.clock - gap - all; // the furthest right it may start
    layout.start_at = std::max(std::min((width - all) / 2, last), gap);
    layout.first = layout.start_at + layout.start + gap;
    return layout;
}

Hit hit(const Layout& layout, int width, int gap, int x) noexcept {
    if (x >= layout.start_at && x < layout.start_at + layout.start) {
        return {Part::start, 0};
    }
    if (x >= width - gap - layout.clock && x < width - gap) {
        return {Part::clock, 0};
    }
    if (layout.button > 0 && x >= layout.first) {
        const int index = (x - layout.first) / (layout.button + gap);
        const int inside = (x - layout.first) % (layout.button + gap);
        if (index < layout.shown && inside < layout.button) {
            return {Part::window, index};
        }
    }
    return {};
}

std::string format_saved(const Saved& saved) {
    return std::string(kSavedHead) + "\nautohide=" + (saved.autohide ? "1" : "0") + "\n";
}

std::optional<Saved> parse_saved(std::string_view text) {
    const std::string off = std::string(kSavedHead) + "\nautohide=0\n", on = std::string(kSavedHead) + "\nautohide=1\n";
    if (text == off) {
        return Saved{false};
    }
    if (text == on) {
        return Saved{true};
    }
    return std::nullopt;
}

bool fills(const Box& window, const Box& screen) noexcept {
    return screen.right > screen.left && screen.bottom > screen.top && window.left <= screen.left && window.top <= screen.top && window.right >= screen.right &&
           window.bottom >= screen.bottom;
}

std::uint64_t mark_of(const std::uint8_t* bytes, std::size_t count) noexcept {
    if (bytes == nullptr || count == 0) {
        return 0;
    }
    std::uint64_t mark = 1469598103934665603ULL; // FNV-1a, eight bytes at a step: a screen's strip in well under a millisecond
    std::size_t i = 0;
    for (; i + 8 <= count; i += 8) {
        std::uint64_t word = 0;
        std::memcpy(&word, bytes + i, 8);
        mark = (mark ^ word) * 1099511628211ULL;
    }
    for (; i < count; ++i) {
        mark = (mark ^ bytes[i]) * 1099511628211ULL;
    }
    return mark != 0 ? mark : 1;
}

bool desktop_class(std::wstring_view name) noexcept {
    return name == L"Progman" || name == L"WorkerW" || name.starts_with(L"WinCppDesktop");
}

KeyResult on_key(KeyState& state, unsigned vk, bool down, bool other_modifiers, bool can_run, bool can_settings, bool shift_alone, bool can_files, bool can_clip, ShellKeys shell) noexcept {
    constexpr unsigned kLeftWin = 0x5B, kRightWin = 0x5C, kHome = 0x24;
    if (vk == kLeftWin || vk == kRightWin) {
        KeyResult out;
        if (!down) {
            const bool tapped = state.win && state.alone && !other_modifiers;
            out.action = tapped ? KeyAction::start : KeyAction::none;
            out.mask_win = state.used || tapped;
            state = {};
        } else if (!state.win) { // a key held down repeats: only the first counts
            state.win = true;
            state.alone = !other_modifiers;
        }
        return out;
    }
    if (!state.win) {
        return {};
    }
    if (down) {
        state.alone = false;
    }
    const bool snip = vk == 'S' && shift_alone;
    KeyAction wanted = snip ? KeyAction::snip : vk == 'R' && can_run ? KeyAction::run : vk == 'I' && can_settings ? KeyAction::settings : vk == 'E' && can_files ? KeyAction::files : vk == 'V' && can_clip ? KeyAction::clip : KeyAction::none;
    bool with_shift = snip;
    if (shell.numbers && vk >= '1' && vk <= '9') {
        wanted = shift_alone ? KeyAction::number_new : KeyAction::number;
        with_shift = shift_alone;
    } else if (shell.windows && vk == 'M') {
        wanted = shift_alone ? KeyAction::restore_all : KeyAction::minimize_all;
        with_shift = shift_alone;
    } else if (shell.windows && wanted == KeyAction::none) {
        wanted = vk == 'D' ? KeyAction::desktop : vk == kHome ? KeyAction::others_down : vk == 'S' || vk == 'Q' ? KeyAction::start : KeyAction::none;
    }
    if (shell.notices && vk == 'N') {
        wanted = KeyAction::notices;
    }
    if (!down) {
        const bool ours = state.held == vk && state.held != 0;
        if (ours) {
            state.held = 0;
        }
        return {KeyAction::none, ours, false}; // the release of a key we took is taken too
    }
    if (wanted == KeyAction::none || (other_modifiers && !with_shift)) {
        return {};
    }
    const bool first = state.held != vk;
    state.held = vk;
    state.used = true;
    const bool numbered = first && (wanted == KeyAction::number || wanted == KeyAction::number_new);
    return {first ? wanted : KeyAction::none, true, false, numbered ? vk - '1' : 0};
}

std::optional<std::vector<std::wstring>> parse_pins(std::string_view text) {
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
            if (line != kPinsHead) {
                return std::nullopt;
            }
            first = false;
            continue;
        }
        pin(out, to_wide(line)); // a line that is no program is skipped: the user may have edited the file
    }
    return first ? std::nullopt : std::optional<std::vector<std::wstring>>(std::move(out));
}

std::string format_pins(const std::vector<std::wstring>& pins) {
    std::string out = std::string(kPinsHead) + "\n";
    for (const std::wstring& one : pins) {
        out += to_utf8(one) + "\n";
    }
    return out;
}

bool same_program(std::wstring_view a, std::wstring_view b) noexcept {
    const auto low = [](wchar_t c) { return c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c + 32) : c; };
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [&low](wchar_t x, wchar_t y) { return low(x) == low(y); });
}

bool can_pin(std::wstring_view exe) {
    if (exe.size() < 8 || exe.size() > 500 || exe[1] != L':' || exe[2] != L'\\' || !same_program(exe.substr(exe.size() - 4), L".exe")) {
        return false;
    }
    if (std::any_of(exe.begin(), exe.end(), [](wchar_t c) { return c < 0x20 || c == L'"' || c == L'*' || c == L'?' || c == L'<' || c == L'>' || c == L'|'; })) {
        return false;
    }
    constexpr std::wstring_view kHost = L"\\applicationframehost.exe";
    return exe.size() < kHost.size() || !same_program(exe.substr(exe.size() - kHost.size()), kHost);
}

bool pin(std::vector<std::wstring>& pins, std::wstring_view exe) {
    if (!can_pin(exe) || pins.size() >= kMaxPins || std::any_of(pins.begin(), pins.end(), [exe](const std::wstring& one) { return same_program(one, exe); })) {
        return false;
    }
    pins.emplace_back(exe);
    return true;
}

bool unpin(std::vector<std::wstring>& pins, std::wstring_view exe) {
    return std::erase_if(pins, [exe](const std::wstring& one) { return same_program(one, exe); }) != 0;
}

std::vector<std::wstring> first_pins(const std::vector<std::wstring>& ours, const std::vector<std::wstring>& windows) {
    std::vector<std::wstring> out;
    for (const std::wstring& one : ours) {
        pin(out, one);
    }
    const bool stands_in = !out.empty();
    constexpr std::wstring_view kExplorer = L"\\explorer.exe";
    for (const std::wstring& one : windows) {
        if (!stands_in || one.size() < kExplorer.size() || !same_program(std::wstring_view(one).substr(one.size() - kExplorer.size()), kExplorer)) {
            pin(out, one);
        }
    }
    return out;
}

std::vector<Item> arrange(const std::vector<std::wstring>& pins, const std::vector<std::wstring>& window_programs) {
    std::vector<Item> out;
    std::vector<bool> placed(window_programs.size(), false);
    for (std::size_t p = 0; p < pins.size(); ++p) {
        Item item{static_cast<int>(p), -1, {}};
        for (std::size_t w = 0; w < window_programs.size(); ++w) {
            if (!placed[w] && same_program(pins[p], window_programs[w])) {
                (item.window < 0 ? item.window : item.others.emplace_back()) = static_cast<int>(w);
                placed[w] = true;
            }
        }
        out.push_back(std::move(item));
    }
    for (std::size_t w = 0; w < window_programs.size(); ++w) {
        if (placed[w]) {
            continue;
        }
        Item item{-1, static_cast<int>(w), {}};
        for (std::size_t next = w + 1; next < window_programs.size() && !window_programs[w].empty(); ++next) {
            if (!placed[next] && same_program(window_programs[w], window_programs[next])) {
                item.others.push_back(static_cast<int>(next));
                placed[next] = true;
            }
        }
        out.push_back(std::move(item));
    }
    return out;
}

namespace {

std::uint32_t u32(std::string_view bytes, std::size_t at) noexcept {
    std::uint32_t out = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        out |= static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + i])) << (8 * i);
    }
    return out;
}

/// The text of at most `most` characters at `at`, up to its end mark; the character after them is the end mark, whatever the sender wrote.
std::wstring text_at(std::string_view bytes, std::size_t at, std::size_t most) {
    std::wstring out;
    for (std::size_t i = 0; i < most && at + 2 * i + 1 < bytes.size(); ++i) {
        const auto c = static_cast<wchar_t>(static_cast<unsigned char>(bytes[at + 2 * i]) | (static_cast<unsigned char>(bytes[at + 2 * i + 1]) << 8));
        if (c == 0) {
            break;
        }
        out += c < 0x20 ? L' ' : c;
    }
    return out;
}

} // namespace

std::wstring quoted(std::wstring_view argument) {
    std::wstring out = L"\"";
    std::size_t slashes = 0;
    for (const wchar_t c : argument) {
        if (c == L'"') {
            out.append(slashes + 1, L'\\'); // the ones before a quote count double, and the quote needs one of its own
        }
        slashes = c == L'\\' ? slashes + 1 : 0;
        out += c;
    }
    return out.append(slashes, L'\\') + L'"';
}

std::optional<TrayMessage> parse_tray(std::string_view bytes) {
    // DWORD signature, DWORD message, then NOTIFYICONDATA with 32-bit handles: cbSize, hWnd, uID, uFlags,
    // uCallbackMessage, hIcon (24 bytes), szTip[128] (256 bytes), dwState, dwStateMask
    constexpr std::size_t kData = 8, kTip = kData + 24, kState = kTip + 256;
    if (bytes.size() < kTip || u32(bytes, 0) != 0x34753423U) {
        return std::nullopt;
    }
    TrayMessage out;
    switch (u32(bytes, 4)) {
    case 0: out.op = TrayOp::add; break;
    case 1: out.op = TrayOp::modify; break;
    case 2: out.op = TrayOp::remove; break;
    case 4: out.op = TrayOp::set_version; break;
    default: return std::nullopt; // NIM_SETFOCUS and what later versions add
    }
    out.icon.window = u32(bytes, kData + 4);
    out.icon.id = u32(bytes, kData + 8);
    const std::uint32_t flags = u32(bytes, kData + 12);
    out.has_callback = (flags & 1) != 0;
    out.has_icon = (flags & 2) != 0;
    out.has_tip = (flags & 4) != 0 && bytes.size() >= kState;
    out.has_state = (flags & 8) != 0 && bytes.size() >= kState + 8;
    out.icon.callback = u32(bytes, kData + 16);
    out.icon.icon = u32(bytes, kData + 20);
    if (out.has_tip) {
        out.icon.tip = text_at(bytes, kTip, 127);
    }
    if ((out.op == TrayOp::add || out.op == TrayOp::modify) && (flags & 0x10) != 0 && bytes.size() >= kState + 8 + 512 + 4 + 128) { // NIF_INFO
        out.has_balloon = true;
        out.balloon_text = text_at(bytes, kState + 8, 255);
        out.balloon_title = text_at(bytes, kState + 8 + 512 + 4, 63); // after uTimeout
    }
    if (out.has_state) {
        const std::uint32_t state = u32(bytes, kState), mask = u32(bytes, kState + 4);
        out.has_state = (mask & 1) != 0; // NIS_HIDDEN
        out.icon.hidden = (state & mask & 1) != 0;
    }
    if (out.op == TrayOp::set_version) {
        // uVersion shares its place with uTimeout, after szInfo[256]
        constexpr std::size_t kVersion = kState + 8 + 512;
        out.icon.version = bytes.size() >= kVersion + 4 ? u32(bytes, kVersion) : 0;
    }
    return out.icon.window == 0 ? std::nullopt : std::optional<TrayMessage>(std::move(out));
}

bool apply_tray(std::vector<TrayIcon>& icons, const TrayMessage& message) {
    const auto at = std::find_if(icons.begin(), icons.end(), [&message](const TrayIcon& one) { return one.window == message.icon.window && one.id == message.icon.id; });
    if (message.op == TrayOp::remove) {
        if (at == icons.end()) {
            return false;
        }
        icons.erase(at);
        return true;
    }
    if (message.op == TrayOp::set_version) {
        if (at != icons.end()) {
            at->version = message.icon.version;
        }
        return false;
    }
    if (at == icons.end()) {
        if (message.op != TrayOp::add || icons.size() >= kMaxTrayIcons) {
            return false;
        }
        TrayIcon fresh;
        fresh.window = message.icon.window;
        fresh.id = message.icon.id;
        icons.push_back(std::move(fresh));
        return apply_tray(icons, TrayMessage{TrayOp::modify, message.has_callback, message.has_icon, message.has_tip, message.has_state, message.icon, false, {}, {}}), true;
    }
    if (message.op == TrayOp::add) {
        return false; // it is there already: Windows refuses a second add too
    }
    if (message.has_callback) {
        at->callback = message.icon.callback;
    }
    if (message.has_icon) {
        at->icon = message.icon.icon;
    }
    if (message.has_tip) {
        at->tip = message.icon.tip;
    }
    if (message.has_state) {
        at->hidden = message.icon.hidden;
    }
    return true;
}

TrayClick tray_click(const TrayIcon& icon, std::uint32_t mouse_message, int x, int y) noexcept {
    if (icon.version >= 4) {
        const std::uint64_t where = (static_cast<std::uint64_t>(static_cast<std::uint16_t>(y)) << 16) | static_cast<std::uint16_t>(x);
        return {icon.callback, where, (static_cast<std::uint64_t>(icon.id & 0xFFFF) << 16) | (mouse_message & 0xFFFF)};
    }
    return {icon.callback, icon.id, mouse_message};
}

int side_width(int tray_icons, bool battery, int icon, int status, int battery_width, int clock, int input, std::span<const int> widgets) noexcept {
    return std::max(tray_icons, 0) * icon + std::max(input, 0) + 2 * status + (battery ? battery_width : 0) + clock + std::accumulate(widgets.begin(), widgets.end(), 0);
}

SideHit side_hit(int x, int tray_icons, bool battery, int icon, int status, int battery_width, int clock, int input, std::span<const int> widgets) noexcept {
    if (x < 0 || icon <= 0) {
        return {};
    }
    for (std::size_t i = 0; i < widgets.size(); ++i) {
        if (x < widgets[i]) {
            return {Side::widget, static_cast<int>(i)};
        }
        x -= widgets[i];
    }
    if (x < tray_icons * icon) {
        return {Side::tray, x / icon};
    }
    x -= std::max(tray_icons, 0) * icon;
    if (x < input) {
        return {Side::input, 0};
    }
    x -= std::max(input, 0);
    if (x < status) {
        return {Side::network, 0};
    }
    if (x < 2 * status) {
        return {Side::volume, 0};
    }
    x -= 2 * status;
    if (battery) {
        if (x < battery_width) {
            return {Side::battery, 0};
        }
        x -= battery_width;
    }
    return x < clock ? SideHit{Side::clock, 0} : SideHit{};
}

bool KeepOff::due(long long now) const noexcept {
    if (ends_ >= kMost && now - first_ < kSpan) {
        return false;
    }
    return now - last_ <= kClose || now % kRare == 0;
}

void KeepOff::ended(long long now) noexcept {
    if (ends_ == 0 || now - first_ >= kSpan) {
        first_ = now;
        ends_ = 0;
    }
    ++ends_;
    last_ = now;
}

std::optional<unsigned long> watched_process(std::wstring_view arguments) {
    constexpr std::wstring_view kWatch = L"--watch ";
    if (!arguments.starts_with(kWatch) || arguments.size() == kWatch.size() || arguments.size() > kWatch.size() + 10) {
        return std::nullopt;
    }
    unsigned long long id = 0;
    for (const wchar_t c : arguments.substr(kWatch.size())) {
        if (c < L'0' || c > L'9') {
            return std::nullopt;
        }
        id = id * 10 + static_cast<unsigned>(c - L'0');
    }
    return id == 0 || id > 0xFFFFFFFFULL ? std::nullopt : std::optional<unsigned long>(static_cast<unsigned long>(id));
}

} // namespace wincpp::taskbar

namespace wincpp::taskbar {

namespace {

std::wstring folded(std::wstring_view text) {
    std::wstring out(text);
    for (wchar_t& c : out) {
        c = static_cast<wchar_t>(std::towlower(c));
    }
    return out;
}

std::vector<std::wstring> words_of(std::wstring_view text) {
    std::vector<std::wstring> words;
    std::wstring word;
    for (const wchar_t c : folded(text)) {
        if (c == L' ' || c == L'\t') {
            if (!word.empty()) {
                words.push_back(std::move(word));
                word.clear();
            }
        } else {
            word += c;
        }
    }
    if (!word.empty()) {
        words.push_back(std::move(word));
    }
    return words;
}

} // namespace

InputLabel input_label(std::wstring_view language, std::wstring_view country, unsigned primary, bool native) {
    InputLabel out;
    for (const wchar_t c : language.substr(0, 3)) {
        out.top += c >= L'a' && c <= L'z' ? static_cast<wchar_t>(c - L'a' + L'A') : c;
    }
    switch (primary) {
    case 0x04: out.bottom = native ? L"\x4E2D" : L"\x82F1"; break; // "middle" for Chinese, "English"
    case 0x11: out.bottom = native ? L"\x3042" : L"A"; break;
    case 0x12: out.bottom = native ? L"\xAC00" : L"A"; break;
    default: out.bottom = std::wstring(country.substr(0, 3)); break;
    }
    return out;
}

std::wstring program_name(std::wstring_view file_name) {
    const std::wstring low = folded(file_name);
    for (const std::wstring_view extension : {std::wstring_view(L".lnk"), std::wstring_view(L".url"), std::wstring_view(L".appref-ms")}) {
        if (low.size() > extension.size() && low.ends_with(extension)) {
            return std::wstring(file_name.substr(0, file_name.size() - extension.size()));
        }
    }
    return std::wstring(file_name);
}

bool start_worthy(std::wstring_view file_name) {
    const std::wstring low = folded(file_name);
    if (!low.ends_with(L".lnk") && !low.ends_with(L".appref-ms")) {
        return false; // ".url": a link to a web site; anything else is no shortcut
    }
    for (const std::wstring_view word : {std::wstring_view(L"uninstall"), std::wstring_view(L"readme"), std::wstring_view(L"read me"), std::wstring_view(L"release notes"),
             std::wstring_view(L"license"), std::wstring_view(L"documentation"), std::wstring_view(L"website"), std::wstring_view(L"web site"), std::wstring_view(L"help")}) {
        if (low.find(word) != std::wstring::npos) {
            return false;
        }
    }
    return true;
}

bool move_pin(std::vector<std::wstring>& pins, std::size_t from, std::size_t to) {
    if (from >= pins.size() || to >= pins.size() || from == to) {
        return false;
    }
    if (from < to) {
        std::rotate(pins.begin() + static_cast<std::ptrdiff_t>(from), pins.begin() + static_cast<std::ptrdiff_t>(from) + 1, pins.begin() + static_cast<std::ptrdiff_t>(to) + 1);
    } else {
        std::rotate(pins.begin() + static_cast<std::ptrdiff_t>(to), pins.begin() + static_cast<std::ptrdiff_t>(from), pins.begin() + static_cast<std::ptrdiff_t>(from) + 1);
    }
    return true;
}

std::vector<Program> arrange_programs(std::vector<Program> own, std::vector<Program> shared) {
    own.insert(own.end(), std::make_move_iterator(shared.begin()), std::make_move_iterator(shared.end()));
    // stable: of equal names the user's own, which came first, stays first and is the one kept
    std::stable_sort(own.begin(), own.end(), [](const Program& a, const Program& b) { return folded(a.name) < folded(b.name); });
    own.erase(std::unique(own.begin(), own.end(), [](const Program& a, const Program& b) { return folded(a.name) == folded(b.name); }), own.end());
    return own;
}

std::vector<std::size_t> find_programs(const std::vector<Program>& programs, std::wstring_view typed) {
    const std::vector<std::wstring> words = words_of(typed);
    std::vector<std::size_t> first, rest;
    for (std::size_t i = 0; i < programs.size(); ++i) {
        const std::wstring name = folded(programs[i].name);
        if (!std::all_of(words.begin(), words.end(), [&name](const std::wstring& word) { return name.find(word) != std::wstring::npos; })) {
            continue;
        }
        (!words.empty() && name.starts_with(words.front()) ? first : rest).push_back(i);
    }
    first.insert(first.end(), rest.begin(), rest.end());
    return first;
}

wchar_t heading_of(std::wstring_view name) {
    while (!name.empty() && (name.front() == L' ' || name.front() == L'\t')) {
        name.remove_prefix(1);
    }
    if (name.empty()) {
        return kSignHeading;
    }
    wchar_t first = name.front();
    if (first >= 0xAC00 && first <= 0xD7A3) { // a Korean syllable: 588 of them share a first consonant
        static constexpr wchar_t kFirst[] = L"\x3131\x3132\x3134\x3137\x3138\x3139\x3141\x3142\x3143\x3145\x3146\x3147\x3148\x3149\x314A\x314B\x314C\x314D\x314E";
        return kFirst[(first - 0xAC00) / 588];
    }
    if ((first >= 0x3400 && first <= 0x9FFF) || (first >= 0xF900 && first <= 0xFAFF)) {
        return kIdeographHeading;
    }
    if (first >= 0xD800 && first <= 0xDFFF) {
        return kSignHeading; // half of a character: emoji, mostly
    }
    wchar_t parts[8] = {};
    if (FoldStringW(MAP_COMPOSITE, &first, 1, parts, static_cast<int>(std::size(parts))) > 0 && ((parts[0] | 0x20) >= L'a' && (parts[0] | 0x20) <= L'z')) {
        first = parts[0]; // an accent on a Latin letter goes; elsewhere it makes another letter (Й, が)
    }
    WORD kind = 0;
    if (!GetStringTypeW(CT_CTYPE1, &first, 1, &kind) || (kind & C1_ALPHA) == 0) {
        return kSignHeading;
    }
    wchar_t capital = first;
    LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, &first, 1, &capital, 1, nullptr, nullptr, 0);
    return capital;
}

std::vector<ListRow> under_headings(const std::vector<Program>& programs, std::vector<std::size_t>& shown) {
    std::vector<std::pair<wchar_t, std::size_t>> named;
    named.reserve(shown.size());
    for (const std::size_t one : shown) {
        named.emplace_back(heading_of(programs[one].name), one);
    }
    // stable: under one heading the programs keep the order they came in. '#' is before every letter
    std::stable_sort(named.begin(), named.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<ListRow> rows;
    rows.reserve(shown.size() + 30);
    for (std::size_t i = 0; i < named.size(); ++i) {
        if (i == 0 || named[i].first != named[i - 1].first) {
            rows.push_back({named[i].first, i});
        }
        rows.push_back({0, i});
        shown[i] = named[i].second;
    }
    return rows;
}

std::vector<ListRow> plain_rows(std::size_t count) {
    std::vector<ListRow> rows(count);
    for (std::size_t i = 0; i < count; ++i) {
        rows[i].shown = i;
    }
    return rows;
}

std::optional<std::vector<std::wstring>> parse_recent(std::string_view text) {
    std::vector<std::wstring> list;
    bool first = true;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (first) {
            if (line != kRecentHead) {
                return std::nullopt;
            }
            first = false;
        } else if (!line.empty() && line.size() <= 2000 && list.size() < kMaxRecent && std::none_of(line.begin(), line.end(), [](char c) { return c >= 0 && c < 0x20; })) {
            list.push_back(to_wide(line));
        }
    }
    return first ? std::nullopt : std::optional(std::move(list));
}

std::string format_recent(const std::vector<std::wstring>& list) {
    std::string out = std::string(kRecentHead) + "\n";
    for (const std::wstring& one : list) {
        out += to_utf8(one) + "\n";
    }
    return out;
}

void remember(std::vector<std::wstring>& list, std::wstring_view path) {
    if (path.empty() || std::any_of(path.begin(), path.end(), [](wchar_t c) { return c < 0x20; })) {
        return;
    }
    const std::wstring line(path);
    std::erase_if(list, [&line](const std::wstring& one) { return folded(one) == folded(line); });
    list.insert(list.begin(), line);
    if (list.size() > kMaxRecent) {
        list.resize(kMaxRecent);
    }
}

std::vector<std::size_t> recent_programs(const std::vector<Program>& programs, const std::vector<std::wstring>& list, std::size_t most) {
    std::vector<std::size_t> out;
    for (const std::wstring& path : list) {
        const auto found = std::find_if(programs.begin(), programs.end(), [wanted = folded(path)](const Program& one) { return folded(one.path) == wanted; });
        if (found != programs.end() && out.size() < most) {
            out.push_back(static_cast<std::size_t>(found - programs.begin()));
        }
    }
    return out;
}

std::optional<std::size_t> grid_at(int x, int y, int cell_w, int cell_h, std::size_t columns, std::size_t count) noexcept {
    if (x < 0 || y < 0 || cell_w <= 0 || cell_h <= 0 || columns == 0) {
        return std::nullopt;
    }
    const std::size_t column = static_cast<std::size_t>(x / cell_w), row = static_cast<std::size_t>(y / cell_h);
    if (column >= columns || row > count / columns) {
        return std::nullopt;
    }
    const std::size_t index = row * columns + column;
    return index < count ? std::optional<std::size_t>(index) : std::nullopt;
}

std::optional<std::size_t> grid_step(std::size_t at, Step step, std::size_t columns, std::size_t count) noexcept {
    if (columns == 0 || at >= count) {
        return std::nullopt;
    }
    switch (step) {
    case Step::left: return at > 0 ? at - 1 : at;
    case Step::right: return at + 1 < count ? at + 1 : at;
    case Step::up: return at >= columns ? std::optional<std::size_t>(at - columns) : std::nullopt;
    case Step::down:
        if (at + columns < count) {
            return at + columns;
        }
        return at / columns < (count - 1) / columns ? std::optional<std::size_t>(count - 1) : std::nullopt;
    }
    return std::nullopt;
}

std::size_t grid_rows(std::size_t count, std::size_t columns, std::size_t most) noexcept {
    return columns == 0 ? 0 : std::min((count + columns - 1) / columns, most);
}

Box menu_place(const Box& bar, const Box& screen, int width, int height, std::optional<long> middle) noexcept {
    const long w = std::min<long>(std::max(width, 1), std::max<long>(screen.right - screen.left, 1));
    const long h = std::min<long>(std::max(height, 1), std::max<long>(screen.bottom - screen.top, 1));
    const bool low = bar.top + bar.bottom >= screen.top + screen.bottom;
    long top = low ? bar.top - h : bar.bottom;
    top = std::clamp(top, screen.top, screen.bottom - h);
    const long left = std::clamp(middle ? *middle - w / 2 : bar.left, screen.left, screen.right - w);
    return {left, top, left + w, top + h};
}

} // namespace wincpp::taskbar

namespace wincpp::taskbar {

Box dock_place(const Box& strip, int wanted_width, int gap) noexcept {
    const long room = strip.right - strip.left, margin = std::max(gap, 0);
    if (room <= 2 * margin || strip.bottom - strip.top <= margin) {
        return strip; // no room to float in
    }
    const long width = std::clamp<long>(wanted_width, std::min(room / 4, room - 2 * margin), room - 2 * margin);
    const long left = strip.left + (room - width) / 2;
    return {left, strip.top, left + width, strip.bottom - margin};
}

namespace {

bool first_half(wchar_t c) noexcept {
    return c >= 0xD800 && c <= 0xDBFF;
}
bool second_half(wchar_t c) noexcept {
    return c >= 0xDC00 && c <= 0xDFFF;
}

std::size_t before(const std::wstring& text, std::size_t at) noexcept {
    if (at == 0) {
        return 0;
    }
    return at >= 2 && second_half(text[at - 1]) && first_half(text[at - 2]) ? at - 2 : at - 1;
}

std::size_t after(const std::wstring& text, std::size_t at) noexcept {
    if (at >= text.size()) {
        return text.size();
    }
    return at + 1 < text.size() && first_half(text[at]) && second_half(text[at + 1]) ? at + 2 : at + 1;
}

/// The start of the word before `at`: over the spaces before it, then over the word.
std::size_t word_before(const std::wstring& text, std::size_t at) noexcept {
    while (at > 0 && text[at - 1] == L' ') {
        --at;
    }
    while (at > 0 && text[at - 1] != L' ') {
        --at;
    }
    return at;
}

std::size_t word_after(const std::wstring& text, std::size_t at) noexcept {
    while (at < text.size() && text[at] != L' ') {
        ++at;
    }
    while (at < text.size() && text[at] == L' ') {
        ++at;
    }
    return at;
}

} // namespace

bool line_key(Line& line, LineKey key) {
    line.caret = std::min(line.caret, line.text.size());
    const Line was = line;
    switch (key) {
    case LineKey::left:
        line.caret = before(line.text, line.caret);
        break;
    case LineKey::right:
        line.caret = after(line.text, line.caret);
        break;
    case LineKey::word_left:
        line.caret = word_before(line.text, line.caret);
        break;
    case LineKey::word_right:
        line.caret = word_after(line.text, line.caret);
        break;
    case LineKey::home:
        line.caret = 0;
        break;
    case LineKey::end:
        line.caret = line.text.size();
        break;
    case LineKey::back:
    case LineKey::word_back: {
        const std::size_t from = key == LineKey::back ? before(line.text, line.caret) : word_before(line.text, line.caret);
        line.text.erase(from, line.caret - from);
        line.caret = from;
        break;
    }
    case LineKey::del:
        line.text.erase(line.caret, after(line.text, line.caret) - line.caret);
        break;
    }
    return line != was;
}

bool line_insert(Line& line, std::wstring_view typed, std::size_t most) {
    line.caret = std::min(line.caret, line.text.size());
    std::wstring clean;
    for (const wchar_t c : typed) {
        if (c == L'\r' || c == L'\n') {
            break;
        }
        if (c >= 32 && c != 127) {
            clean.push_back(c);
        }
    }
    const std::size_t room = most > line.text.size() ? most - line.text.size() : 0;
    if (clean.size() > room) {
        clean.resize(room);
        if (!clean.empty() && first_half(clean.back())) {
            clean.pop_back(); // never half a character
        }
    }
    if (clean.empty()) {
        return false;
    }
    line.text.insert(line.caret, clean);
    line.caret += clean.size();
    return true;
}

} // namespace wincpp::taskbar
