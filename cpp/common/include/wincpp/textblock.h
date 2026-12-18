// A marked block of lines inside a text file somebody else owns (the hosts file): added as one piece, removed as one piece.
// Pure functions on the file's bytes.
#pragma once
#include <string>
#include <string_view>

namespace wincpp {

bool has_block(std::string_view text, std::string_view begin) noexcept;

/// `text`, an empty line, then the begin marker, `body` (whole lines, each ending in CRLF) and the end marker.
std::string with_block(std::string_view text, std::string_view begin, std::string_view body, std::string_view end);

/// The text without the block (and without the empty line put before it). Unchanged when the markers are not both there in order.
std::string strip_block(std::string_view text, std::string_view begin, std::string_view end);

} // namespace wincpp
