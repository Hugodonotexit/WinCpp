// Search inside files without a text index: "text:<phrase> [*.ext ...] [C:\folder]". The index server names the
// candidate files (it knows every file name); the asking program reads them itself, with the user's own rights. The
// server runs as SYSTEM and must never read a file on a user's behalf. Nothing in here touches a file.
#pragma once
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace wincpp::content {

inline constexpr std::string_view kPrefix = "text:";
inline constexpr std::size_t kMaxHits = 100;
inline constexpr unsigned long long kMaxFileBytes = 16ULL << 20; // bigger files (logs, dumps) are skipped
inline constexpr std::size_t kMaxExtensions = 64;
inline constexpr unsigned long long kMaxDocumentBytes = kMaxFileBytes * 4; // PDF and Office files are mostly pictures

struct Query {
    std::string phrase;                  // lower case
    std::vector<std::string> extensions; // lower case, without the dot
    std::optional<std::string> folder;   // without a trailing backslash; nothing: the user's profile
    bool operator==(const Query&) const = default;
};
/// Nothing: not a search inside files, or no phrase yet. A folder ("C:\...") takes the rest of the line, so it may
/// hold spaces. Without "*.ext" words the usual text and source extensions are searched.
std::optional<Query> parse(std::string_view typed);
std::vector<std::string> default_extensions();

/// What the asking program sends the server: the folder, a line break, the extensions with commas.
std::string list_request(std::string_view folder, std::span<const std::string> extensions);
struct ListRequest {
    std::string folder; // lower case, with one trailing backslash
    std::vector<std::string> extensions;
    bool operator==(const ListRequest&) const = default;
};
/// Nothing for a request without a folder on a drive ("C:\...") or without a usable extension.
std::optional<ListRequest> parse_list_request(std::string_view payload);

/// Whether a text file's bytes hold the lower-case phrase, without regard to case. UTF-8, UTF-16 with a byte order
/// mark and single-byte texts (the system's code page and Windows-1251) are read; a file with zero bytes in its start
/// is taken for binary and never matches. Documents are unpacked first: see doctext.h.
bool holds(std::string_view file_bytes, std::string_view phrase);
/// Every reading of a file's bytes in which holds() looks for a phrase, lowered and joined by line breaks: holds() is
/// true exactly when the phrase is in one of them. Empty for a binary. For the fingerprint of a file.
std::string searchable(std::string_view file_bytes);
/// Folders nobody means when searching their texts: version control and package folders, and, when the whole
/// profile is searched, the programs' own data.
bool skipped(std::string_view path, bool whole_profile);

} // namespace wincpp::content
