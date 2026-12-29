#include <wincpp/config.h>

#include <algorithm>
#include <charconv>
#include <iterator>

#include <windows.h>

#include <wincpp/files.h>
#include <wincpp/text.h>

namespace wincpp {

namespace {

std::string_view trim(std::string_view s) noexcept {
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
    while (!s.empty() && blank(s.front())) {
        s.remove_prefix(1);
    }
    while (!s.empty() && blank(s.back())) {
        s.remove_suffix(1);
    }
    return s;
}

} // namespace

Result<Config> Config::parse(std::string_view text, std::wstring_view where) {
    Config config;
    if (text.starts_with("\xEF\xBB\xBF")) {
        text.remove_prefix(3);
    }
    std::string section;
    bool versioned = false;
    std::size_t line_no = 0;
    while (!text.empty()) {
        const std::size_t nl = text.find('\n');
        const std::string_view line = trim(text.substr(0, nl));
        text.remove_prefix(nl == std::string_view::npos ? text.size() : nl + 1);
        ++line_no;
        if (line.empty() || line.front() == ';' || line.front() == '#') {
            continue;
        }
        const Error bad_line{tf<Text::config_bad_line>(where, line_no)};
        if (line.front() == '[') {
            if (line.back() != ']' || trim(line.substr(1, line.size() - 2)).empty()) {
                return bad_line;
            }
            section = trim(line.substr(1, line.size() - 2));
            continue;
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos || trim(line.substr(0, eq)).empty()) {
            return bad_line;
        }
        const std::string_view key = trim(line.substr(0, eq));
        const std::string_view value = trim(line.substr(eq + 1));
        if (!versioned) {
            // the first setting says which format the rest is in
            if (!section.empty() || key != "version") {
                return Error{tf<Text::config_no_version>(where)};
            }
            int version = 0;
            const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), version);
            if (ec != std::errc() || end != value.data() + value.size()) {
                return bad_line;
            }
            if (version != kConfigVersion) {
                return Error{tf<Text::config_bad_version>(where, version, kConfigVersion)};
            }
            versioned = true;
            continue;
        }
        config.set(section, key, value);
    }
    return config;
}

std::string Config::serialize() const {
    std::string out = "version=" + std::to_string(kConfigVersion) + "\n";
    std::vector<std::string_view> sections{""};
    for (const Item& item : items_) {
        if (std::find(sections.begin(), sections.end(), item.section) == sections.end()) {
            sections.push_back(item.section);
        }
    }
    for (const std::string_view section : sections) {
        if (!section.empty()) {
            out += "\n[";
            out += section;
            out += "]\n";
        }
        for (const Item& item : items_) {
            if (item.section == section) {
                out += item.key + "=" + item.value + "\n";
            }
        }
    }
    return out;
}

std::optional<std::string> Config::get(std::string_view section, std::string_view key) const {
    for (const Item& item : items_) {
        if (item.section == section && item.key == key) {
            return item.value;
        }
    }
    return std::nullopt;
}

void Config::set(std::string_view section, std::string_view key, std::string_view value) {
    std::string clean(value);
    for (char& c : clean) {
        if (c == '\r' || c == '\n') {
            c = ' '; // a value is one line
        }
    }
    for (Item& item : items_) {
        if (item.section == section && item.key == key) {
            item.value = std::move(clean);
            return;
        }
    }
    items_.push_back(Item{std::string(section), std::string(key), std::move(clean)});
}

std::vector<std::string> Config::sections() const {
    std::vector<std::string> out;
    for (const Item& item : items_) {
        if (std::find(out.begin(), out.end(), item.section) == out.end()) {
            out.push_back(item.section);
        }
    }
    return out;
}

Result<Config> load_config(const std::filesystem::path& path) {
    auto text = read_file(path);
    if (!text) {
        return text.error();
    }
    if (!text.value()) {
        return Config{};
    }
    return Config::parse(*text.value(), path.native());
}

Result<void> save_config(const std::filesystem::path& path, const Config& config) {
    return write_file_atomic(path, config.serialize());
}

void apply_configured_language() {
    // WINCPP_LANG overrides the file for this process only, as WINCPP_STYLE does for the style: to look at a language
    char forced[16] = {};
    const DWORD n = GetEnvironmentVariableA("WINCPP_LANG", forced, static_cast<DWORD>(std::size(forced)));
    if (n > 0 && n < std::size(forced)) {
        if (const auto lang = lang_from_code(std::string_view(forced, n))) {
            set_lang(*lang);
            return;
        }
    }
    const auto config = load_config(config_path());
    if (!config) {
        return; // an unreadable settings file must not stop a program from starting: the Windows language stays
    }
    if (const auto code = config.value().get("general", "language")) {
        if (const auto lang = lang_from_code(*code)) {
            set_lang(*lang);
        }
    }
}

} // namespace wincpp
