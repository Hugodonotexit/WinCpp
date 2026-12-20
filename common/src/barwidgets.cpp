#include <wincpp/barwidgets.h>

namespace wincpp::barwidgets {

namespace {

/// At most `max` bytes, never ending inside a UTF-8 character.
std::string_view cut(std::string_view text, std::size_t max) noexcept {
    if (text.size() <= max) {
        return text;
    }
    std::size_t end = max;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) {
        --end;
    }
    return text.substr(0, end);
}

} // namespace

std::string format(std::span<const std::string> texts) {
    std::string out(kHead);
    std::size_t count = 0;
    for (const std::string& text : texts) {
        std::string line(cut(text, kMaxText));
        for (char& c : line) {
            if (static_cast<unsigned char>(c) < 0x20 || c == 0x7F) {
                c = ' ';
            }
        }
        if (line.find_first_not_of(' ') == std::string::npos) {
            continue;
        }
        if (count++ >= kMaxWidgets) {
            break;
        }
        out += line + '\n';
    }
    return out;
}

std::optional<std::vector<std::string>> parse(std::string_view bytes) {
    if (!bytes.starts_with(kHead)) {
        return std::nullopt;
    }
    bytes.remove_prefix(kHead.size());
    std::vector<std::string> out;
    while (!bytes.empty() && out.size() < kMaxWidgets) {
        const std::size_t end = bytes.find('\n');
        std::string_view line = bytes.substr(0, end);
        bytes.remove_prefix(end == std::string_view::npos ? bytes.size() : end + 1);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }
        // a line of spaces only is no widget: format() leaves it out as well
        bool clean = line.find_first_not_of(' ') != std::string_view::npos && line.size() <= kMaxText;
        for (const char c : line) {
            clean = clean && static_cast<unsigned char>(c) >= 0x20 && c != 0x7F;
        }
        if (clean) {
            out.emplace_back(line);
        }
    }
    return out;
}

} // namespace wincpp::barwidgets
