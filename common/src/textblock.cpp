#include <wincpp/textblock.h>

namespace wincpp {

namespace {

std::string_view without_line_ends(std::string_view text, bool at_end) noexcept {
    const auto is_end = [](char c) { return c == '\r' || c == '\n'; };
    if (at_end) {
        while (!text.empty() && is_end(text.back())) {
            text.remove_suffix(1);
        }
    } else {
        while (!text.empty() && is_end(text.front())) {
            text.remove_prefix(1);
        }
    }
    return text;
}

} // namespace

bool has_block(std::string_view text, std::string_view begin) noexcept {
    return !begin.empty() && text.find(begin) != std::string_view::npos;
}

std::string with_block(std::string_view text, std::string_view begin, std::string_view body, std::string_view end) {
    std::string out(without_line_ends(text, true));
    if (!out.empty()) {
        out += "\r\n\r\n";
    }
    out += begin;
    out += "\r\n";
    out += body;
    out += end;
    out += "\r\n";
    return out;
}

std::string strip_block(std::string_view text, std::string_view begin, std::string_view end) {
    const std::size_t a = begin.empty() ? std::string_view::npos : text.find(begin);
    const std::size_t b = a == std::string_view::npos || end.empty() ? std::string_view::npos : text.find(end, a + begin.size());
    if (b == std::string_view::npos) {
        return std::string(text);
    }
    std::string_view tail = text.substr(b + end.size());
    if (tail.starts_with("\r\n")) {
        tail.remove_prefix(2);
    } else if (tail.starts_with("\n")) {
        tail.remove_prefix(1);
    }
    const std::string_view head = without_line_ends(text.substr(0, a), true);
    if (head.empty()) {
        return std::string(tail);
    }
    return std::string(head) + "\r\n" + std::string(tail);
}

} // namespace wincpp
