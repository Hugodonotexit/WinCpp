#include "runcore.h"

#include <algorithm>

#include <wincpp/index.h>
#include <wincpp/utf16.h>

namespace wincpp::launcher {

namespace {

std::wstring_view trim(std::wstring_view s) {
    while (!s.empty() && (s.front() == L' ' || s.front() == L'\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\t' || s.back() == L'\r')) {
        s.remove_suffix(1);
    }
    return s;
}

std::wstring lower(std::wstring_view s) {
    return to_wide(index::lower(to_utf8(s)));
}

bool same(std::wstring_view a, std::wstring_view b) {
    return lower(a) == lower(b);
}

bool has_scheme(std::wstring_view line) {
    const std::wstring low = lower(line);
    for (const std::wstring_view scheme : {L"http://", L"https://", L"shell:", L"ms-settings:", L"file:", L"mailto:"}) {
        if (low.starts_with(scheme)) {
            return true;
        }
    }
    return false;
}

bool ends_with(std::wstring_view text, std::wstring_view end) {
    return text.size() >= end.size() && same(text.substr(text.size() - end.size()), end);
}

} // namespace

namespace recent {

std::optional<std::vector<std::wstring>> parse(std::string_view text) {
    std::vector<std::wstring> out;
    bool first = true;
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        if (first) {
            first = false;
            if (line != kHead) {
                return std::nullopt;
            }
            continue;
        }
        const bool clean = std::none_of(line.begin(), line.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20; });
        if (!line.empty() && line.size() <= kMaxLine && clean && out.size() < kMaxRuns) {
            out.push_back(to_wide(line));
        }
    }
    if (first) {
        return std::nullopt;
    }
    return out;
}

std::string format(std::span<const std::wstring> list) {
    std::string out(kHead);
    out += '\n';
    for (const std::wstring& line : list) {
        out += to_utf8(line) + '\n';
    }
    return out;
}

void remember(std::vector<std::wstring>& list, std::wstring_view line, std::size_t max) {
    line = trim(line);
    const bool clean = std::none_of(line.begin(), line.end(), [](wchar_t c) { return c < 0x20; });
    if (line.empty() || line.size() > kMaxLine || !clean) {
        return;
    }
    forget(list, line);
    list.insert(list.begin(), std::wstring(line));
    if (list.size() > max) {
        list.resize(max);
    }
}

bool forget(std::vector<std::wstring>& list, std::wstring_view line) {
    const std::size_t before = list.size();
    std::erase_if(list, [line](const std::wstring& entry) { return same(entry, line); });
    return list.size() != before;
}

} // namespace recent

namespace run {

bool is_run(std::wstring_view typed) noexcept {
    typed = trim(typed);
    return !typed.empty() && typed.front() == L'>';
}

std::wstring_view line_of(std::wstring_view typed) noexcept {
    typed = trim(typed);
    if (!typed.empty() && typed.front() == L'>') {
        typed.remove_prefix(1);
    }
    return trim(typed);
}

Command split(std::wstring_view line, const std::function<bool(const std::wstring&)>& exists) {
    line = trim(line);
    Command out;
    if (!line.empty() && line.front() == L'"') {
        const std::size_t close = line.find(L'"', 1);
        out.file = line.substr(1, close == std::wstring_view::npos ? close : close - 1);
        out.arguments = close == std::wstring_view::npos ? std::wstring() : std::wstring(trim(line.substr(close + 1)));
    } else if (has_scheme(line) || exists(std::wstring(line))) {
        out.file = line;
    } else {
        const std::size_t space = line.find(L' ');
        out.file = line.substr(0, space);
        out.arguments = space == std::wstring_view::npos ? std::wstring() : std::wstring(trim(line.substr(space + 1)));
    }
    const bool bare = out.file.find_first_of(L"\\/:") == std::wstring::npos;
    if (bare && ends_with(out.file, L".cpl")) {
        out.arguments = out.arguments.empty() ? out.file : out.file + L" " + out.arguments;
        out.file = L"control.exe";
    }
    return out;
}

bool can_admin(std::wstring_view file) {
    if (file.empty() || has_scheme(file)) {
        return false;
    }
    const std::size_t slash = file.find_last_of(L"\\/"), dot = file.rfind(L'.');
    if (dot == std::wstring_view::npos || (slash != std::wstring_view::npos && dot < slash)) {
        return true; // "regedit", "C:\tools\prog": a command by its name
    }
    for (const std::wstring_view end : {L".exe", L".com", L".bat", L".cmd", L".msc", L".lnk", L".cpl", L".msi"}) {
        if (ends_with(file, end)) {
            return true;
        }
    }
    return false;
}

std::span<const Known> known() {
    static constexpr Known kKnown[] = {{L"cmd", Text::run_k_cmd}, {L"powershell", Text::run_k_powershell}, {L"control", Text::run_k_control},
        {L"regedit", Text::run_k_regedit}, {L"taskmgr", Text::run_k_taskmgr}, {L"services.msc", Text::run_k_services}, {L"devmgmt.msc", Text::run_k_devices},
        {L"diskmgmt.msc", Text::run_k_disks}, {L"appwiz.cpl", Text::run_k_programs}, {L"ncpa.cpl", Text::run_k_network}, {L"msconfig", Text::run_k_msconfig},
        {L"winver", Text::run_k_winver}};
    return kKnown;
}

std::optional<PathParts> path_parts(std::wstring_view line) {
    line = trim(line);
    if (!line.empty() && line.front() == L'"') {
        line.remove_prefix(1); // an open quote is how a path with spaces starts
    }
    const bool drive = line.size() >= 3 && ((line[0] | 32) >= L'a' && (line[0] | 32) <= L'z') && line[1] == L':' && line[2] == L'\\';
    const bool share = line.size() >= 5 && line[0] == L'\\' && line[1] == L'\\' && line[2] != L'\\';
    if ((!drive && !share) || line.find_first_of(L"\"*?<>|") != std::wstring_view::npos || line.size() > 1000) {
        return std::nullopt;
    }
    const std::size_t cut = line.rfind(L'\\');
    if (share) {
        // "\\server\share\" is the first folder that can be listed
        const std::size_t server = line.find(L'\\', 2);
        if (server == std::wstring_view::npos || cut <= server || line.find(L'\\', server + 1) == std::wstring_view::npos) {
            return std::nullopt;
        }
    }
    return PathParts{std::wstring(line.substr(0, cut + 1)), std::wstring(line.substr(cut + 1))};
}

std::wstring program_name(std::wstring_view file) {
    std::wstring low = lower(file);
    if (low.size() <= 4 || !low.ends_with(L".exe") || low.find_first_of(L"\\/ ") != std::wstring::npos) {
        return {};
    }
    low.resize(low.size() - 4);
    return low;
}

std::vector<Suggestion> suggest(std::wstring_view line, std::span<const std::wstring> history, std::size_t max, const Around& around) {
    line = trim(line);
    std::vector<Suggestion> out;
    const auto add = [&out, max](Suggestion one) {
        const bool there = std::any_of(out.begin(), out.end(), [&one](const Suggestion& have) { return same(have.line, one.line); });
        if (!there && out.size() < max) {
            out.push_back(std::move(one));
        }
    };
    const std::span<const Known> all = known();
    if (line.empty()) {
        for (const std::wstring& past : history) {
            add({past, Source::history, 0});
        }
        for (std::size_t i = 0; i < all.size(); ++i) {
            add({std::wstring(all[i].command), Source::known, i});
        }
        return out;
    }
    const std::wstring low = lower(line);
    // the line as typed first: Enter runs what is in the box. A known command by exactly that name describes it.
    const auto exact = std::find_if(all.begin(), all.end(), [&low](const Known& one) { return one.command == low; });
    add(exact != all.end() ? Suggestion{std::wstring(line), Source::known, static_cast<std::size_t>(exact - all.begin())} : Suggestion{std::wstring(line), Source::typed, 0});
    if (const auto parts = path_parts(line)) {
        // a path is being typed: what lies there comes before lines that merely look alike. Half of the rows at most.
        const std::wstring want = lower(parts->folder + parts->start);
        std::size_t taken = 0;
        for (const std::wstring& entry : around.entries) {
            if (taken < (max + 1) / 2 && lower(entry).starts_with(want) && !same(entry, line)) {
                add({entry, Source::entry, 0});
                ++taken;
            }
        }
    }
    const bool one_word = low.find_first_of(L" \\/:") == std::wstring::npos;
    for (const bool start : {true, false}) {
        for (const std::wstring& past : history) {
            const std::size_t at = lower(past).find(low);
            if (start ? at == 0 : at != std::wstring::npos) {
                add({past, Source::history, 0});
            }
        }
        for (std::size_t i = 0; i < all.size(); ++i) {
            const std::size_t at = all[i].command.find(low);
            const bool described = !start && lower(t(all[i].description)).find(low) != std::wstring::npos;
            if (start ? at == 0 : (at != std::wstring_view::npos || described)) {
                add({std::wstring(all[i].command), Source::known, i});
            }
        }
        if (start && one_word) {
            for (const std::wstring& program : around.programs) {
                if (program.starts_with(low) && program != low) {
                    add({program, Source::program, 0});
                }
            }
        }
    }
    return out;
}

} // namespace run

} // namespace wincpp::launcher
