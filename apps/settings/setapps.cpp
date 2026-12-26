#include "setapps.h"

#include <algorithm>
#include <cwchar>
#include <iterator>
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

/// Whether a command removes the program instead of changing it: some programs register one as their ModifyPath.
bool removes(std::wstring_view command) {
    const std::wstring low = lower_ascii(command);
    return low.find(L"uninst") != std::wstring::npos || low.find(L"remove") != std::wstring::npos || (low.find(L"msiexec") != std::wstring::npos && (low.find(L"/x") != std::wstring::npos || low.find(L"-x") != std::wstring::npos));
}

/// How many columns of a console a character takes: winget lines its table up by them.
std::size_t cells(char32_t c) noexcept {
    if ((c >= 0x300 && c <= 0x36F) || (c >= 0x200B && c <= 0x200F) || (c >= 0xFE00 && c <= 0xFE0F)) {
        return 0; // written over the character before
    }
    return (c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0xA4CF && c != 0x303F) || (c >= 0xA960 && c <= 0xA97F) || (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0xF900 && c <= 0xFAFF) || (c >= 0xFE30 && c <= 0xFE6F) ||
            (c >= 0xFF00 && c <= 0xFF60) || (c >= 0xFFE0 && c <= 0xFFE6) || (c >= 0x1F300 && c <= 0x1FAFF) || (c >= 0x20000 && c <= 0x3FFFD) ? 2 : 1;
}

/// A line of the table as one entry per column of the console; the second column of a wide character is 0.
std::u32string laid_out(std::string_view line) {
    std::u32string out;
    for (std::size_t i = 0; i < line.size();) {
        const auto first = static_cast<unsigned char>(line[i]);
        const std::size_t length = first < 0x80 ? 1 : first >= 0xF0 ? 4 : first >= 0xE0 ? 3 : first >= 0xC0 ? 2 : 1;
        char32_t c = length == 1 ? first : first & (0x7FU >> length);
        for (std::size_t more = 1; more < length && i + more < line.size(); ++more) {
            c = (c << 6) | (static_cast<unsigned char>(line[i + more]) & 0x3FU);
        }
        i += length;
        const std::size_t width = cells(c);
        if (width != 0) {
            out.push_back(c);
            out.append(width - 1, U'\0');
        }
    }
    return out;
}

std::wstring narrowed(std::u32string_view cells_of) {
    std::wstring out;
    for (const char32_t c : cells_of) {
        if (c > 0xFFFF) {
            out.push_back(static_cast<wchar_t>(0xD800 + ((c - 0x10000) >> 10)));
            out.push_back(static_cast<wchar_t>(0xDC00 + ((c - 0x10000) & 0x3FF)));
        } else if (c != 0) {
            out.push_back(static_cast<wchar_t>(c));
        }
    }
    return std::wstring(trim(out));
}

bool is_package_id(std::wstring_view id) noexcept {
    const auto allowed = [](wchar_t c) { return c > L' ' && c != 0x7F && std::wstring_view(L"\\/:*?\"<>|").find(c) == std::wstring_view::npos; }; // winget's own rule
    const std::size_t dot = id.find(L'.');
    return id.size() <= 128 && dot != std::wstring_view::npos && dot != 0 && dot + 1 < id.size() && id.front() != L'-' && std::all_of(id.begin(), id.end(), allowed);
}

/// The word that starts in this column; nothing when none does.
std::wstring word_at(std::u32string_view line, std::size_t column) {
    if (column >= line.size() || column == 0 || line[column - 1] != U' ' || line[column] == U' ') {
        return {};
    }
    return narrowed(line.substr(column, std::min(line.find(U' ', column), line.size()) - column));
}

/// ".de", ".pt-BR": what the id of a program's package for one language has more than the program's own.
bool is_language(std::wstring_view rest) noexcept {
    const auto lower = [](wchar_t c) { return c >= L'a' && c <= L'z'; };
    const auto upper = [](wchar_t c) { return c >= L'A' && c <= L'Z'; };
    if (rest.size() < 3 || rest[0] != L'.' || !lower(rest[1]) || !lower(rest[2])) {
        return false;
    }
    rest.remove_prefix(3);
    if (!rest.empty() && lower(rest[0])) { // "ach"
        rest.remove_prefix(1);
    }
    return rest.empty() || (rest.size() == 3 && rest[0] == L'-' && upper(rest[1]) && upper(rest[2]));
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
        App app = {name, clean(r.publisher), clean(r.version), std::wstring(trim(r.uninstall)), r.size_kb, r.per_user, std::wstring(trim(r.icon))};
        const bool product = r.windows_installer && r.key.size() == 38 && r.key.front() == L'{' && r.key.back() == L'}'; // installed by Windows Installer, which knows it by this id
        if (product && lower_ascii(app.uninstall).find(L"msiexec") != std::wstring::npos) {
            app.uninstall = L"MsiExec.exe /X" + r.key; // the registry often says /I, which opens the installer instead
        }
        if (r.no_remove) {
            app.uninstall.clear();
        }
        if (!r.no_modify) {
            app.change = product ? L"MsiExec.exe /I" + r.key : std::wstring(trim(r.modify));
            if (removes(app.change) || (!product && app.change == app.uninstall)) {
                app.change.clear();
            }
        }
        if (product && !r.no_repair) {
            app.repair = L"MsiExec.exe /f" + r.key;
        }
        out.push_back(std::move(app));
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

bool store_app_stays(std::wstring_view package_name) noexcept {
    static constexpr std::wstring_view kStay[] = {L"Microsoft.WindowsStore", L"Microsoft.StorePurchaseApp", L"Microsoft.DesktopAppInstaller", L"Microsoft.SecHealthUI", L"Microsoft.MicrosoftEdge.Stable", L"Microsoft.Winget.Source"};
    return std::find(std::begin(kStay), std::end(kStay), package_name) != std::end(kStay);
}

std::optional<std::wstring> search_arguments(std::wstring_view typed) {
    std::wstring words = clean(typed.substr(0, 100));
    std::erase(words, L'"'); // the text stands between two of them
    while (!words.empty() && (words.back() == L'\\' || words.back() == L' ')) { // a backslash would take the closing one with it
        words.pop_back();
    }
    if (words.size() < 2 && !(words.size() == 1 && words[0] > 0x2E80)) { // one Chinese character is a word
        return std::nullopt;
    }
    return L"search --query \"" + words + L"\" --source winget --count 400 --disable-interactivity";
}

std::optional<std::wstring> install_arguments(std::wstring_view id) {
    if (!is_package_id(id)) {
        return std::nullopt;
    }
    return L"install --id \"" + std::wstring(id) + L"\" --exact --source winget --disable-interactivity --accept-package-agreements"; // the user was told of the licence
}

std::vector<Package> found_packages(std::string_view output) {
    std::u32string head;
    std::vector<std::u32string> lines;
    bool table = false;
    for (std::size_t at = 0, end = 0; (end = output.find('\n', at)) != std::string_view::npos; at = end + 1) { // a last line without an end was cut off
        std::string_view line = output.substr(at, end - at);
        if (const std::size_t back = line.find_last_not_of('\r'); back != std::string_view::npos) {
            line = line.substr(0, back + 1);
        } else {
            continue;
        }
        if (const std::size_t over = line.rfind('\r'); over != std::string_view::npos) {
            line.remove_prefix(over + 1); // it wrote over a sign of progress
        }
        if (table) {
            lines.push_back(laid_out(line));
        } else if (line.size() > 3 && line.find_first_not_of('-') == std::string_view::npos) {
            table = true;
        } else {
            head = laid_out(line);
        }
    }
    std::size_t column = 0, most = 0;
    for (std::size_t i = 1; i < head.size(); ++i) {
        if (head[i] != U' ' && head[i - 1] == U' ') {
            const auto ids = static_cast<std::size_t>(std::count_if(lines.begin(), lines.end(), [i](const std::u32string& line) { return is_package_id(word_at(line, i)); }));
            if (ids > most) {
                most = ids;
                column = i;
            }
        }
    }
    std::vector<Package> out;
    for (const std::u32string& line : lines) {
        Package one = {{}, column != 0 ? word_at(line, column) : std::wstring(), {}};
        if (!is_package_id(one.id)) {
            continue;
        }
        one.name = clean(narrowed(std::u32string_view(line).substr(0, column)));
        std::size_t next = std::min(line.find(U' ', column), line.size());
        while (next < line.size() && line[next] == U' ') {
            ++next;
        }
        one.version = word_at(line, next);
        if (std::none_of(out.begin(), out.end(), [&one](const Package& has) { return one.id == has.id; })) {
            out.push_back(std::move(one));
        }
    }
    const std::vector<Package> all = out;
    for (const Package& main : all) { // three endings that look like languages are chance (".dev"), more are not
        const auto one_of_its = [&main](const Package& other) { return other.id.starts_with(main.id) && is_language(std::wstring_view(other.id).substr(main.id.size())); };
        if (std::count_if(all.begin(), all.end(), one_of_its) > 3) {
            std::erase_if(out, one_of_its);
        }
    }
    return out;
}

Install install_result(unsigned long code) noexcept {
    switch (code) {
    case 0: return Install::done;
    case 1641:       // Windows Installer: the restart has begun
    case 3010:       // and: a restart is needed
    case 0x8A150109: // winget's own words for the two
    case 0x8A15010B: return Install::restart;
    case 0x8A15002B: // nothing newer
    case 0x8A150061:
    case 0x8A15010D: return Install::already;
    case 1223:
    case 1602:
    case 0x800704C7: // the same as an HRESULT: No to the question for administrator rights
    case 0x80070642:
    case 0x8A15010C: return Install::cancelled;
    default: return Install::failed;
    }
}

} // namespace wincpp::settings
