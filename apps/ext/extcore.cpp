#include "extcore.h"

#include <algorithm>
#include <charconv>

#include <windows.h>

#include <shlobj.h>
#include <wil/resource.h>

#include <wincpp/config.h>
#include <wincpp/files.h>
#include <wincpp/processes.h>
#include <wincpp/text.h>
#include <wincpp/utf16.h>

namespace fs = std::filesystem;

namespace wincpp::ext {

namespace {

constexpr std::string_view kBlank = " \t";

bool lower_or_digit(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }
    return out;
}

std::wstring lower(std::wstring_view s) {
    std::wstring out(s);
    CharLowerBuffW(out.data(), static_cast<DWORD>(out.size()));
    return out;
}

/// CON, NUL, COM1 ...: Windows takes these for devices, whatever follows a dot.
bool device_name(std::string_view part) {
    const std::string name = lower(part.substr(0, part.find('.')));
    return name == "con" || name == "prn" || name == "aux" || name == "nul" || (name.size() == 4 && (name.starts_with("com") || name.starts_with("lpt")) && name[3] >= '0' && name[3] <= '9');
}

std::vector<std::string_view> words(std::string_view text) {
    std::vector<std::string_view> out;
    for (std::size_t at = text.find_first_not_of(kBlank); at != std::string_view::npos; at = text.find_first_not_of(kBlank, at)) {
        const std::size_t end = std::min(text.find_first_of(kBlank, at), text.size());
        out.push_back(text.substr(at, end - at));
        at = end;
    }
    return out;
}

/// Letters, digits, dots, - and _: what GitHub lets the names of owners, repositories, and most tags be made of.
bool plain_name(std::string_view s, bool slash = false) noexcept {
    return !s.empty() && s.size() <= 100 && s != "." && s.find("..") == std::string_view::npos && std::ranges::all_of(s, [slash](char c) {
        return lower_or_digit(c) || (c >= 'A' && c <= 'Z') || c == '.' || c == '-' || c == '_' || (slash && c == '/');
    });
}

/// As the C runtime and PowerShell read an argument back.
std::wstring as_argument(std::wstring_view argument) {
    std::wstring out = L"\"";
    std::size_t slashes = 0;
    for (const wchar_t c : argument) {
        if (c == L'\\') {
            ++slashes;
        } else {
            out.append(c == L'"' ? slashes + 1 : 0, L'\\'); // those before a quote count twice, and the quote needs one
            slashes = 0;
        }
        out += c;
    }
    out.append(slashes, L'\\');
    return out + L"\"";
}

} // namespace

bool good_id(std::string_view id) noexcept {
    return id.size() >= 2 && id.size() <= 40 && id.front() >= 'a' && id.front() <= 'z' && id.back() != '-' && std::ranges::all_of(id, [](char c) { return lower_or_digit(c) || c == '-'; }) && !device_name(id);
}

std::optional<Command> parse_command(std::string_view text) {
    const std::size_t end = std::min(text.find_first_of(kBlank), text.size());
    std::string file(text.substr(0, end));
    std::ranges::replace(file, '/', '\\');
    const std::string_view kind = std::string_view(file).substr(file.size() - std::min<std::size_t>(file.size(), 4));
    if (file.size() > 200 || (lower(kind) != ".exe" && lower(kind) != ".ps1")) {
        return std::nullopt;
    }
    for (std::string_view rest = file;;) {
        const std::size_t slash = rest.find('\\');
        const std::string_view part = rest.substr(0, slash);
        if (part.empty() || part.front() == '.' || part.back() == '.' || device_name(part) || part.find_first_of(":*?\"<>|%") != std::string_view::npos) {
            return std::nullopt;
        }
        if (slash == std::string_view::npos) {
            break;
        }
        rest.remove_prefix(slash + 1);
    }
    const std::size_t next = text.find_first_not_of(kBlank, end);
    return Command{to_wide(file), next == std::string_view::npos ? std::wstring() : to_wide(text.substr(next))};
}

Result<Extension> parse(std::string_view text, std::wstring_view where) {
    const auto bad = [where](std::string_view section, std::string_view key) {
        return Error{tf<Text::ext_bad_manifest>(where, L"[" + to_wide(section) + L"] " + to_wide(key))};
    };
    if (text.size() > kMaxManifest) {
        return Error{io_error(where, ERROR_FILE_TOO_LARGE)};
    }
    const auto read = Config::parse(text, where);
    if (!read) {
        return read.error();
    }
    const Config& config = read.value();
    // one line, short enough for a row
    const auto words_of = [&config](std::string_view section, std::string_view key, std::size_t most) {
        std::wstring out = to_wide(config.get(section, key).value_or(""));
        std::erase_if(out, [](wchar_t c) { return c < 0x20 || c == 0x7F || (c >= 0x202A && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069); }); // nor what turns the writing direction
        return out.substr(0, most);
    };
    Extension out;
    out.id = config.get("extension", "id").value_or("");
    if (!good_id(out.id)) {
        return bad("extension", "id");
    }
    out.name = words_of("extension", "name", 60);
    if (out.name.empty()) {
        return bad("extension", "name");
    }
    out.release = words_of("extension", "release", 30);
    if (out.release.empty()) {
        return bad("extension", "release");
    }
    out.about = words_of("extension", "about", 200);
    out.author = words_of("extension", "author", 60);
    out.needs = config.get("extension", "needs").value_or("");
    if (out.needs.size() > 20 || out.needs.find_first_not_of("0123456789.") != std::string::npos) {
        return bad("extension", "needs");
    }
    out.package_url = config.get("package", "zip").value_or("");
    out.package_sha = lower(config.get("package", "sha256").value_or(""));
    if (!out.package_url.empty() && (out.package_sha.size() != 64 || out.package_sha.find_first_not_of("0123456789abcdef") != std::string::npos)) {
        return bad("package", "sha256");
    }
    std::size_t parts = 0;
    for (const std::string& section : config.sections()) {
        const std::size_t dot = section.find('.');
        const std::string kind = section.substr(0, dot);
        if (dot == std::string::npos || (kind != "look" && kind != "menu" && kind != "widget")) {
            continue;
        }
        const std::string id = section.substr(dot + 1);
        const std::wstring name = words_of(section, "name", 60);
        if (!good_id(id) || ++parts > kMaxParts) {
            return bad(section, "");
        }
        if (name.empty()) {
            return bad(section, "name");
        }
        if (kind == "look") {
            Look look{id, name, config.get(section, "base").value_or(""), {}};
            if (look.base.empty()) {
                return bad(section, "base");
            }
            for (const char* const key : {"background", "line", "hover", "active", "accent", "text", "dim"}) {
                const std::string colour = lower(config.get(section, key).value_or(""));
                if (colour.size() != 7 || colour.front() != '#' || colour.find_first_not_of("0123456789abcdef", 1) != std::string::npos) {
                    return bad(section, key);
                }
                look.palette += (look.palette.empty() ? "" : " ") + colour;
            }
            out.looks.push_back(std::move(look));
            continue;
        }
        const auto run = parse_command(config.get(section, "run").value_or(""));
        if (!run) {
            return bad(section, "run");
        }
        if (kind == "menu") {
            MenuCommand one{id, name, *run, {}};
            const std::string files = config.get(section, "files").value_or("");
            for (const std::string_view word : words(files)) {
                one.kinds.push_back(lower(to_wide(word)));
                if (one.kinds.back() != L"*" && one.kinds.back() != L"folder" && (word.size() < 2 || word.front() != '.')) {
                    return bad(section, "files");
                }
            }
            if (one.kinds.empty()) {
                return bad(section, "files");
            }
            out.menu.push_back(std::move(one));
            continue;
        }
        Widget one{id, name, *run, std::nullopt, 0};
        if (const auto click = config.get(section, "click")) {
            one.click = parse_command(*click);
            if (!one.click) {
                return bad(section, "click");
            }
        }
        if (const auto every = config.get(section, "every")) {
            const auto [end, ec] = std::from_chars(every->data(), every->data() + every->size(), one.every);
            if (ec != std::errc() || end != every->data() + every->size() || one.every < 5 || one.every > 86400) {
                return bad(section, "every"); // starting a program more often costs more than one that stays
            }
        }
        out.widgets.push_back(std::move(one));
    }
    if (parts == 0 && out.package_url.empty()) {
        return bad("look.*, menu.*, widget.*", "");
    }
    return out;
}

bool is_for(const MenuCommand& command, std::wstring_view name, bool folder) {
    const std::size_t dot = name.rfind(L'.');
    const std::wstring kind = folder ? L"folder" : dot == std::wstring_view::npos ? std::wstring() : lower(name.substr(dot));
    return std::ranges::any_of(command.kinds, [&](const std::wstring& one) { return one == L"*" ? !folder : one == kind; });
}

std::wstring widget_line(std::string_view utf8) {
    std::wstring out = to_wide(utf8.substr(0, 512));
    for (wchar_t& c : out) {
        c = c < 0x20 || c == 0x7F ? L' ' : c;
    }
    const std::size_t first = out.find_first_not_of(L' ');
    out = first == std::wstring::npos ? std::wstring() : out.substr(first, out.find_last_not_of(L' ') + 1 - first);
    std::size_t most = 32;
    if (out.size() > most) {
        most -= IS_HIGH_SURROGATE(out[most - 1]) ? 1 : 0; // never half a character
        out.resize(most);
    }
    return out;
}

std::optional<Origin> parse_origin(std::string_view typed) {
    while (!typed.empty() && kBlank.find(typed.front()) != std::string_view::npos) {
        typed.remove_prefix(1);
    }
    while (!typed.empty() && kBlank.find(typed.back()) != std::string_view::npos) {
        typed.remove_suffix(1);
    }
    const std::string plain = lower(typed);
    bool address = false;
    for (const std::string_view start : {"https://github.com/", "https://www.github.com/", "github.com/"}) {
        if (plain.starts_with(start)) {
            typed.remove_prefix(start.size());
            address = true;
            break;
        }
    }
    Origin out;
    if (address) {
        typed = typed.substr(0, typed.find_first_of("?#"));
        while (typed.ends_with('/')) {
            typed.remove_suffix(1);
        }
    } else if (const std::size_t at = typed.find('@'); at != std::string_view::npos) {
        out.ref = typed.substr(at + 1);
        typed = typed.substr(0, at);
        if (!plain_name(out.ref, true)) {
            return std::nullopt;
        }
    }
    const std::size_t slash = typed.find('/');
    if (slash == std::string_view::npos) {
        return std::nullopt;
    }
    out.owner = typed.substr(0, slash);
    std::string_view rest = typed.substr(slash + 1);
    const std::size_t end = rest.find('/');
    out.repository = rest.substr(0, end);
    if (end != std::string_view::npos) { // a page of the repository: one that names a version
        rest.remove_prefix(end + 1);
        for (const std::string_view page : {"tree/", "commit/", "releases/tag/"}) {
            if (address && rest.starts_with(page)) {
                out.ref = rest.substr(page.size());
            }
        }
        if (!plain_name(out.ref, true)) {
            return std::nullopt;
        }
    }
    if (out.repository.ends_with(".git")) {
        out.repository.resize(out.repository.size() - 4);
    }
    return plain_name(out.owner) && plain_name(out.repository) ? std::optional(out) : std::nullopt;
}

std::string origin_text(const Origin& origin) {
    return origin.owner + "/" + origin.repository + (origin.ref.empty() ? "" : "@" + origin.ref);
}

bool is_commit(std::string_view text) noexcept {
    return text.size() == 40 && text.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

Result<std::optional<Listing>> parse_listing(std::string_view text, std::string_view id, std::wstring_view where) {
    const auto config = Config::parse(text, where);
    if (!config) {
        return config.error();
    }
    const auto bad = [where](const wchar_t* key) { return Error{tf<Text::ext_bad_manifest>(where, key)}; };
    if (config.value().get("extension", "id") != std::string(id)) {
        return bad(L"[extension] id");
    }
    const auto repository = config.value().get("extension", "repository");
    if (!repository) {
        return std::optional<Listing>();
    }
    const auto origin = parse_origin(*repository);
    if (!origin || !origin->ref.empty()) {
        return bad(L"[extension] repository");
    }
    Listing out{*origin, config.value().get("extension", "commit").value_or("")};
    if (!is_commit(out.commit)) {
        return bad(L"[extension] commit");
    }
    return std::optional(std::move(out));
}

std::optional<std::string> parse_link(std::wstring_view arguments) {
    constexpr std::wstring_view kStart = L"--link \"wincpp:extension/";
    if (!arguments.starts_with(kStart) || !arguments.ends_with(L'"') || arguments.size() <= kStart.size()) {
        return std::nullopt;
    }
    std::string id = to_utf8(arguments.substr(kStart.size(), arguments.size() - kStart.size() - 1));
    return good_id(id) ? std::optional(std::move(id)) : std::nullopt;
}

bool package_belongs(std::string_view url, const Origin& origin) noexcept {
    const std::string start = lower("https://github.com/" + origin.owner + "/" + origin.repository + "/releases/download/");
    return lower(url).starts_with(start) && url.find("..") == std::string_view::npos && url.find_first_of("?#% \\") == std::string_view::npos;
}

// ---- what is installed ----

fs::path root() {
    wchar_t given[MAX_PATH] = {}; // as config_path() does with APPDATA: a profile folder named for this process
    if (const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", given, MAX_PATH); n > 3 && n < MAX_PATH && given[1] == L':' && given[2] == L'\\') {
        return fs::path(given) / L"WinCpp" / L"extensions";
    }
    wil::unique_cotaskmem_string local;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) {
        return {};
    }
    return fs::path(local.get()) / L"WinCpp" / L"extensions";
}

std::vector<Installed> installed(const fs::path& root) {
    std::vector<Installed> out;
    std::error_code ec;
    for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path& note = it->path();
        const std::string id = to_utf8(note.stem().native());
        if (note.extension() != L".ini" || !good_id(id)) {
            continue;
        }
        Installed one;
        one.folder = root / note.stem();
        one.extension.id = id;
        one.extension.name = note.stem().native();
        if (const auto config = load_config(note)) {
            one.from = config.value().get("installed", "from").value_or("");
            one.commit = config.value().get("installed", "commit").value_or("");
            one.on = config.value().get("installed", "on").value_or("1") != "0";
            one.store = config.value().get("installed", "store") == "1";
        } else {
            one.trouble = config.error().message;
        }
        const fs::path manifest = one.folder / kManifestName;
        const auto text = read_file(manifest);
        if (!text || !text.value()) {
            one.trouble = text ? io_error(manifest.native(), ERROR_FILE_NOT_FOUND).message : text.error().message;
        } else if (auto parsed = parse(*text.value(), manifest.native()); !parsed) {
            one.trouble = parsed.error().message;
        } else if (parsed.value().id != id) {
            one.trouble = tf<Text::ext_bad_manifest>(manifest.native(), L"[extension] id");
        } else {
            one.extension = std::move(parsed).value();
        }
        out.push_back(std::move(one));
    }
    std::ranges::sort(out, [](const Installed& a, const Installed& b) {
        const int order = CompareStringEx(LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE, a.extension.name.c_str(), -1, b.extension.name.c_str(), -1, nullptr, nullptr, 0);
        return order != CSTR_EQUAL ? order == CSTR_LESS_THAN : a.extension.id < b.extension.id;
    });
    return out;
}

std::vector<Installed> in_use() {
    if (is_elevated()) {
        return {};
    }
    std::vector<Installed> all = installed(root());
    std::erase_if(all, [](const Installed& one) { return !one.on || !one.trouble.empty(); });
    return all;
}

Result<void> write_note(const fs::path& root, const Installed& one) {
    Config note;
    note.set("installed", "from", one.from);
    note.set("installed", "commit", one.commit);
    note.set("installed", "on", one.on ? "1" : "0");
    if (one.store) {
        note.set("installed", "store", "1");
    }
    return save_config(root / to_wide(one.extension.id + ".ini"), note);
}

std::wstring command_line(const fs::path& folder, const Command& command, const std::vector<std::wstring>& last) {
    std::wstring out = as_argument((folder / command.file).native());
    if (lower(std::wstring_view(command.file)).ends_with(L".ps1")) {
        wchar_t system[MAX_PATH] = {};
        GetSystemDirectoryW(system, MAX_PATH);
        // "RemoteSigned" lets our own copy of a script run, and still none marked as downloaded
        out = as_argument(std::wstring(system) + L"\\WindowsPowerShell\\v1.0\\powershell.exe") + L" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy RemoteSigned -File " + out;
    }
    if (!command.arguments.empty()) {
        out += L" " + command.arguments;
    }
    for (const std::wstring& argument : last) {
        out += L" " + as_argument(argument);
    }
    return out;
}

} // namespace wincpp::ext
