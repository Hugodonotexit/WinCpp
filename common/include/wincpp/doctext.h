// The text of a document for the search inside files: plain text in several encodings, and Office Open XML
// (.docx, .xlsx, .pptx are zip files of XML; Windows has no filter for them without Office). PDF and the old Office
// formats go through Windows' own filters, in a process apart: see apps/search/docfilter.h.
#pragma once
#include <optional>
#include <string>
#include <string_view>

namespace wincpp::doctext {

inline constexpr std::size_t kMaxText = 32U << 20; // of one document, unpacked

enum class Kind { plain, ooxml, filter };
/// By the file's extension, any case: docx/xlsx/pptx are ooxml, pdf/doc/xls/ppt go to a filter, the rest is plain.
Kind kind_of(std::string_view path);

/// Raw deflate (RFC 1951). Nothing for damaged input and for output longer than `max`.
std::optional<std::string> inflate(std::string_view packed, std::size_t max);
/// The words of a .docx, .xlsx or .pptx; nothing when the bytes are not such a zip or it is damaged.
std::optional<std::string> ooxml_text(std::string_view zip);
/// Tags go (Word splits one word across several of them); the end of a paragraph or cell becomes a line break.
void strip_tags(std::string_view xml, std::string& out);
/// A text file as UTF-8: UTF-8 itself, UTF-16 with a byte order mark, or single-byte text read with the system's
/// code page and with Windows-1251 too (so Russian files are found on a Western system). Empty for a binary.
std::string plain_text(std::string_view bytes);

} // namespace wincpp::doctext
