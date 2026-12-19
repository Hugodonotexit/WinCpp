#include "modcore.h"

#include <algorithm>
#include <charconv>

#include <wincpp/index.h>

namespace wincpp::launcher::mods {

namespace {

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
        s.remove_suffix(1);
    }
    return s;
}

std::string ascii_lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c + 32);
        }
    }
    return out;
}

/// Calls `each` with every line, without its line break.
template <typename F>
void lines(std::string_view text, F each) {
    while (!text.empty()) {
        const std::size_t end = text.find('\n');
        if (!each(text.substr(0, end))) {
            return;
        }
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
    }
}

std::string escape(std::string_view s) {
    std::string out;
    for (const char c : s) {
        out += c == '\\' ? "\\\\" : c == '\n' ? "\\n" : c == '\t' ? "\\t" : c == '\r' ? "\\r" : std::string(1, c);
    }
    return out;
}

std::optional<std::string> unescape(std::string_view s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '\\') {
            out += s[i];
            continue;
        }
        if (++i >= s.size()) {
            return std::nullopt;
        }
        switch (s[i]) {
        case '\\': out += '\\'; break;
        case 'n': out += '\n'; break;
        case 't': out += '\t'; break;
        case 'r': out += '\r'; break;
        default: return std::nullopt;
        }
    }
    return out;
}

} // namespace

Head parse_head(std::string_view source) {
    Head head;
    if (source.starts_with("\xEF\xBB\xBF")) {
        source.remove_prefix(3);
    }
    lines(source, [&head](std::string_view line) {
        line = trim(line);
        if (!line.starts_with("--")) {
            return line.empty(); // the head ends at the first line of code
        }
        line = trim(line.substr(2));
        const std::size_t colon = line.find(':');
        if (colon == std::string_view::npos) {
            return true;
        }
        const std::string key = ascii_lower(trim(line.substr(0, colon)));
        const std::string_view value = trim(line.substr(colon + 1));
        if (key == "name") {
            head.name = value.substr(0, 80);
        } else if (key == "author") {
            head.author = value.substr(0, 80);
        } else if (key == "description") {
            head.description = value.substr(0, 300);
        } else if (key == "permissions") {
            std::string_view rest = value;
            while (!rest.empty()) {
                const std::size_t comma = rest.find_first_of(", ");
                const std::string_view one = trim(rest.substr(0, comma));
                if (!one.empty() && head.permissions.size() < 16) {
                    head.permissions.push_back(ascii_lower(one));
                }
                rest = comma == std::string_view::npos ? std::string_view() : rest.substr(comma + 1);
            }
        }
        return true;
    });
    return head;
}

std::vector<std::string> unknown_permissions(const Head& head) {
    std::vector<std::string> out;
    for (const std::string& permission : head.permissions) {
        if (permission != kClipboard && permission != kWindows && permission != kTyping) {
            out.push_back(permission);
        }
    }
    return out;
}

bool allowed(const Head& head, std::string_view permission) {
    return std::find(head.permissions.begin(), head.permissions.end(), permission) != head.permissions.end();
}

std::optional<Hotkey> parse_hotkey(std::string_view text) {
    Hotkey out;
    bool has_key = false;
    while (true) {
        const std::size_t plus = text.find('+');
        const std::string part = ascii_lower(trim(text.substr(0, plus)));
        if (part.empty() || has_key) {
            return std::nullopt; // "Ctrl++", or something after the key
        }
        if (part == "alt") {
            out.modifiers |= 1;
        } else if (part == "ctrl" || part == "control") {
            out.modifiers |= 2;
        } else if (part == "shift") {
            out.modifiers |= 4;
        } else if (part == "win") {
            out.modifiers |= 8;
        } else {
            has_key = true;
            if (part.size() == 1 && ((part[0] >= 'a' && part[0] <= 'z') || (part[0] >= '0' && part[0] <= '9'))) {
                out.key = static_cast<unsigned>(part[0] >= 'a' ? part[0] - 32 : part[0]);
            } else if (part[0] == 'f' && part.size() <= 3) {
                unsigned n = 0;
                const auto [end, error] = std::from_chars(part.data() + 1, part.data() + part.size(), n);
                if (error != std::errc() || end != part.data() + part.size() || n < 1 || n > 24) {
                    return std::nullopt;
                }
                out.key = 0x70 + n - 1; // VK_F1
            } else {
                static constexpr std::pair<std::string_view, unsigned> kNamed[] = {{"space", 0x20}, {"enter", 0x0D}, {"tab", 0x09}, {"insert", 0x2D}, {"delete", 0x2E},
                    {"home", 0x24}, {"end", 0x23}, {"pageup", 0x21}, {"pagedown", 0x22}, {"up", 0x26}, {"down", 0x28}, {"left", 0x25}, {"right", 0x27}, {"pause", 0x13}};
                const auto found = std::find_if(std::begin(kNamed), std::end(kNamed), [&part](const auto& named) { return named.first == part; });
                if (found == std::end(kNamed)) {
                    return std::nullopt;
                }
                out.key = found->second;
            }
        }
        if (plus == std::string_view::npos) {
            break;
        }
        text.remove_prefix(plus + 1);
    }
    if (!has_key || (out.modifiers & ~4U) == 0) {
        return std::nullopt;
    }
    // the system's own, and the search card's: Alt+Space, Alt+Tab, Alt+F4, Ctrl+Alt+Delete, Win+L, Win+R, Win+I, Win+D, Win+E
    static constexpr Hotkey kTaken[] = {{1, 0x20}, {1, 0x09}, {1, 0x73}, {3, 0x2E}, {8, 'L'}, {8, 'R'}, {8, 'I'}, {8, 'D'}, {8, 'E'}};
    if (std::find(std::begin(kTaken), std::end(kTaken), out) != std::end(kTaken)) {
        return std::nullopt;
    }
    return out;
}

OpenAs open_kind(std::string_view target) {
    if (target.empty() || target.size() > 2000 || std::any_of(target.begin(), target.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20 || c == '"'; })) {
        return OpenAs::refused;
    }
    const std::string low = ascii_lower(target);
    for (const std::string_view scheme : {"https://", "http://", "ms-settings:", "shell:"}) {
        if (low.starts_with(scheme)) {
            return low.size() > scheme.size() ? OpenAs::address : OpenAs::refused;
        }
    }
    // a full path on a drive, with nothing after it that the shell would read as more than a name
    const bool letter = (low[0] >= 'a' && low[0] <= 'z');
    if (low.size() < 3 || !letter || low[1] != ':' || low[2] != '\\' || low.find_first_of("/*?<>|", 2) != std::string::npos || low.find(':', 2) != std::string::npos) {
        return OpenAs::refused;
    }
    const std::size_t slash = low.rfind('\\'), dot = low.rfind('.');
    if (low.back() == '.' || low.back() == ' ') {
        return OpenAs::refused; // Windows drops these, and what is left may be a program
    }
    if (dot == std::string::npos || dot < slash) {
        return OpenAs::path; // a folder, or a file nothing is registered for
    }
    static constexpr std::string_view kDocuments[] = {"txt", "md", "log", "csv", "json", "xml", "pdf", "doc", "docx", "xls", "xlsx", "ppt", "pptx", "rtf", "odt", "ods",
        "png", "jpg", "jpeg", "gif", "bmp", "webp", "svg", "ico", "mp3", "wav", "flac", "ogg", "m4a", "mp4", "mkv", "avi", "mov", "webm", "zip", "7z", "epub"};
    const std::string_view extension = std::string_view(low).substr(dot + 1);
    return std::find(std::begin(kDocuments), std::end(kDocuments), extension) != std::end(kDocuments) ? OpenAs::path : OpenAs::refused;
}

std::string format_store(const Store& store) {
    std::string out(kStoreHead);
    out += '\n';
    for (const auto& [key, value] : store) {
        out += escape(key) + '\t';
        if (const bool* flag = std::get_if<bool>(&value)) {
            out += *flag ? "b\t1" : "b\t0";
        } else if (const double* number = std::get_if<double>(&value)) {
            char text[40] = {};
            const auto [end, error] = std::to_chars(text, text + sizeof(text), *number);
            out += "n\t" + std::string(text, error == std::errc() ? end : text);
        } else {
            out += "s\t" + escape(std::get<std::string>(value));
        }
        out += '\n';
    }
    return out;
}

std::optional<Store> parse_store(std::string_view text) {
    if (text.size() > kMaxStoreBytes * 2) {
        return std::nullopt;
    }
    Store out;
    bool first = true, good = true;
    lines(text, [&](std::string_view line) {
        if (first) {
            first = false;
            good = trim(line) == kStoreHead;
            return good;
        }
        if (line.empty()) {
            return true;
        }
        const std::size_t tab = line.find('\t');
        if (tab == std::string_view::npos || tab + 2 >= line.size() || line[tab + 2] != '\t') {
            good = false;
            return false;
        }
        const auto key = unescape(line.substr(0, tab));
        const std::string_view body = line.substr(tab + 3);
        if (!key || key->empty() || key->size() > kMaxKey) {
            good = false;
            return false;
        }
        switch (line[tab + 1]) {
        case 'b':
            if (body != "0" && body != "1") {
                good = false;
                return false;
            }
            out[*key] = body == "1";
            break;
        case 'n': {
            double number = 0;
            const auto [end, error] = std::from_chars(body.data(), body.data() + body.size(), number);
            if (error != std::errc() || end != body.data() + body.size()) {
                good = false;
                return false;
            }
            out[*key] = number;
            break;
        }
        case 's': {
            const auto value = unescape(body);
            if (!value) {
                good = false;
                return false;
            }
            out[*key] = *value;
            break;
        }
        default:
            good = false;
            return false;
        }
        return true;
    });
    if (first || !good) {
        return std::nullopt;
    }
    return out;
}

std::map<std::string, std::string> parse_settings(std::string_view text) {
    std::map<std::string, std::string> out;
    if (text.starts_with("\xEF\xBB\xBF")) {
        text.remove_prefix(3);
    }
    lines(text, [&out](std::string_view line) {
        line = trim(line);
        const std::size_t equals = line.find('=');
        if (line.empty() || line.front() == '#' || equals == std::string_view::npos) {
            return true;
        }
        const std::string_view key = trim(line.substr(0, equals));
        if (!key.empty() && key.size() <= kMaxKey && out.size() < 200) {
            out[std::string(key)] = trim(line.substr(equals + 1));
        }
        return true;
    });
    return out;
}

std::optional<Listed> parse_listed(std::string_view text, std::string_view head) {
    Listed out;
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
            if (line != head) {
                return std::nullopt;
            }
            first = false;
            continue;
        }
        const auto hex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); };
        if (line.size() < 66 || line[64] != ' ' || !std::all_of(line.begin(), line.begin() + 64, hex) || !mod_name(line.substr(65)) || out.size() >= 1000) {
            return std::nullopt;
        }
        out.insert_or_assign(std::string(line.substr(65)), std::string(line.substr(0, 64)));
    }
    return first ? std::nullopt : std::optional<Listed>(std::move(out));
}

std::string format_listed(const Listed& list, std::string_view head) {
    std::string out = std::string(head) + "\n";
    for (const auto& [file, sha] : list) {
        out += sha + " " + file + "\n";
    }
    return out;
}

Review review_of(const Listed& reviewed, std::string_view file_name, std::string_view sha) noexcept {
    for (const auto& [file, listed] : reviewed) {
        // Windows knows one file under any case of its name
        if (file.size() == file_name.size() && std::equal(file.begin(), file.end(), file_name.begin(), [](char a, char b) { return (a | 32) == (b | 32) || a == b; })) {
            return listed == sha ? Review::reviewed : Review::changed;
        }
    }
    return Review::unreviewed;
}

bool may_run(const Head& head, Review review, bool allowed_by_user) noexcept {
    return head.permissions.empty() || review == Review::reviewed || allowed_by_user;
}

std::optional<std::string> mod_name(std::string_view file_name) {
    constexpr std::string_view kEnd = ".lua";
    if (file_name.size() <= kEnd.size() || file_name.size() > 80 || ascii_lower(file_name.substr(file_name.size() - kEnd.size())) != kEnd) {
        return std::nullopt;
    }
    const std::string_view name = file_name.substr(0, file_name.size() - kEnd.size());
    const bool good = std::all_of(name.begin(), name.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == ' ';
    });
    if (!good || name.front() == '.' || name.front() == ' ' || name.back() == '.' || name.back() == ' ') {
        return std::nullopt;
    }
    return std::string(name);
}

} // namespace wincpp::launcher::mods

namespace wincpp::launcher::mods {

bool valid_abbreviation(std::string_view text) noexcept {
    return text.size() >= 2 && text.size() <= 32 && std::none_of(text.begin(), text.end(), [](char c) { return static_cast<unsigned char>(c) <= 0x20 || c == 0x7F; });
}

void Typed::type(wchar_t c) {
    if (last_.size() >= 64) {
        last_.erase(0, 32);
    }
    last_ += c;
}

void Typed::erase() {
    if (last_.empty()) {
        return;
    }
    last_.pop_back();
    if (!last_.empty() && last_.back() >= 0xD800 && last_.back() <= 0xDBFF) {
        last_.pop_back(); // the first half of a pair: Backspace takes the whole character
    }
}

void Typed::clear() noexcept {
    last_.clear();
}

std::optional<std::size_t> Typed::match(const std::vector<std::wstring>& abbreviations) const {
    std::optional<std::size_t> best;
    for (std::size_t i = 0; i < abbreviations.size(); ++i) {
        const std::wstring& one = abbreviations[i];
        if (!one.empty() && last_.ends_with(one) && (!best || one.size() > abbreviations[*best].size())) {
            best = i;
        }
    }
    return best;
}

std::vector<Stroke> strokes(std::wstring_view abbreviation, std::wstring_view text) {
    std::vector<Stroke> out;
    for (const wchar_t c : abbreviation) {
        if (c < 0xDC00 || c > 0xDFFF) { // the second half of a pair is the same character as the first
            out.push_back({false, 0x08});
        }
    }
    for (const wchar_t c : text) {
        if (c == L'\n') {
            out.push_back({false, 0x0D});
        } else if (c == L'\t') {
            out.push_back({false, 0x09});
        } else if (c >= 0x20 && c != 0x7F) {
            out.push_back({true, static_cast<std::uint16_t>(c)});
        }
    }
    return out;
}

std::string one_line(std::string_view text, std::size_t max_bytes) {
    std::string out;
    bool gap = false;
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte <= 0x20 || byte == 0x7F) {
            gap = !out.empty();
            continue;
        }
        if (gap) {
            out += ' ';
            gap = false;
        }
        out += c;
    }
    if (out.size() > max_bytes) {
        std::size_t cut = max_bytes;
        while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) {
            --cut; // not inside a character
        }
        out.resize(cut);
        while (!out.empty() && out.back() == ' ') {
            out.pop_back();
        }
    }
    return out;
}

} // namespace wincpp::launcher::mods
