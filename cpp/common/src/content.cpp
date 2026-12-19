#include <wincpp/content.h>

#include <algorithm>
#include <cstring>

#include <wincpp/doctext.h>
#include <wincpp/index.h>
#include <wincpp/utf16.h>

namespace wincpp::content {

namespace {

constexpr std::string_view kDefault[] = {"txt", "md", "log", "csv", "tsv", "json", "xml", "yaml", "yml", "toml", "ini", "cfg", "conf", "env", "html", "htm", "css", "scss",
    "js", "mjs", "ts", "jsx", "tsx", "vue", "svelte", "rs", "c", "h", "cpp", "hpp", "cc", "cs", "java", "kt", "py", "go", "rb", "php", "swift", "lua", "sql", "sh", "ps1",
    "psm1", "bat", "cmd", "reg", "cmake", "tex", "srt", "gradle", "properties", "pdf", "doc", "docx", "xls", "xlsx", "ppt", "pptx"};

std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
        s.remove_suffix(1);
    }
    return s;
}

bool is_letter(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

/// An extension as a request may carry it: letters, digits, '_' and '-', at most 16 of them.
bool good_extension(std::string_view e) {
    return !e.empty() && e.size() <= 16 && std::all_of(e.begin(), e.end(), [](char c) { return is_letter(c) || (c >= '0' && c <= '9') || c == '_' || c == '-'; });
}

/// Where a folder ("C:\...") starts in `text`: a drive letter at the start or after a space.
std::optional<std::size_t> folder_start(std::string_view text) {
    for (std::size_t i = 0; i + 2 < text.size(); ++i) {
        if (is_letter(text[i]) && text[i + 1] == ':' && text[i + 2] == '\\' && (i == 0 || text[i - 1] == ' ')) {
            return i;
        }
    }
    return std::nullopt;
}

} // namespace

std::vector<std::string> default_extensions() {
    return {std::begin(kDefault), std::end(kDefault)};
}

std::optional<Query> parse(std::string_view typed) {
    std::string_view rest = trim(typed);
    if (rest.size() < kPrefix.size() || index::lower(rest.substr(0, kPrefix.size())) != kPrefix) {
        return std::nullopt;
    }
    rest = trim(rest.substr(kPrefix.size()));
    Query out;
    if (const auto at = folder_start(rest)) {
        std::string_view folder = trim(rest.substr(*at));
        while (folder.size() > 3 && folder.back() == '\\') {
            folder.remove_suffix(1);
        }
        out.folder = std::string(folder);
        rest = trim(rest.substr(0, *at));
    }
    for (;;) { // "*.ext" words at the end
        const std::size_t space = rest.rfind(' ');
        const std::string_view word = space == std::string_view::npos ? rest : rest.substr(space + 1);
        if (!word.starts_with("*.") || !good_extension(word.substr(2)) || out.extensions.size() >= kMaxExtensions) {
            break;
        }
        out.extensions.insert(out.extensions.begin(), index::lower(word.substr(2)));
        rest = space == std::string_view::npos ? std::string_view() : trim(rest.substr(0, space));
    }
    if (rest.empty()) {
        return std::nullopt;
    }
    out.phrase = index::lower(rest);
    if (out.extensions.empty()) {
        out.extensions = default_extensions();
    }
    return out;
}

std::string list_request(std::string_view folder, std::span<const std::string> extensions) {
    std::string out(folder);
    out += '\n';
    for (std::size_t i = 0; i < extensions.size(); ++i) {
        out += (i == 0 ? "" : ",") + extensions[i];
    }
    return out;
}

std::optional<ListRequest> parse_list_request(std::string_view payload) {
    const std::size_t line = payload.find('\n');
    if (line == std::string_view::npos) {
        return std::nullopt;
    }
    std::string_view folder = trim(payload.substr(0, line));
    while (!folder.empty() && folder.back() == '\\') {
        folder.remove_suffix(1);
    }
    // a whole path on a drive, with nothing that could step out of it again
    if (folder.size() < 2 || !is_letter(folder[0]) || folder[1] != ':' || (folder.size() > 2 && folder[2] != '\\') || folder.find("\\..") != std::string_view::npos ||
        std::any_of(folder.begin(), folder.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20; })) {
        return std::nullopt;
    }
    ListRequest out;
    out.folder = index::lower(folder) + '\\';
    std::string_view rest = payload.substr(line + 1);
    while (!rest.empty() && out.extensions.size() < kMaxExtensions) {
        const std::size_t comma = rest.find(',');
        const std::string_view one = trim(rest.substr(0, comma));
        if (good_extension(one)) {
            out.extensions.push_back(index::lower(one));
        }
        rest = comma == std::string_view::npos ? std::string_view() : rest.substr(comma + 1);
    }
    if (out.extensions.empty()) {
        return std::nullopt;
    }
    return out;
}

bool holds(std::string_view bytes, std::string_view phrase) {
    if (phrase.empty() || bytes.empty()) {
        return false;
    }
    const bool utf16 = bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF && static_cast<unsigned char>(bytes[1]) == 0xFE;
    if (!utf16) {
        if (bytes.substr(0, 4096).find('\0') != std::string_view::npos) {
            return false; // a program, a picture, an archive
        }
        if (index::contains_word(bytes, phrase)) {
            return true; // UTF-8, and the plain letters of any single-byte text, without a copy
        }
        if (std::all_of(phrase.begin(), phrase.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; })) {
            return false;
        }
    }
    return index::lower(doctext::plain_text(bytes)).find(phrase) != std::string::npos;
}

std::string searchable(std::string_view bytes) {
    const bool utf16 = bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF && static_cast<unsigned char>(bytes[1]) == 0xFE;
    if (bytes.empty() || (!utf16 && bytes.substr(0, 4096).find('\0') != std::string_view::npos)) {
        return {};
    }
    std::string out;
    if (!utf16) {
        out = index::lower(bytes); // what contains_word compares with
        if (std::all_of(bytes.begin(), bytes.end(), [](char c) { return static_cast<unsigned char>(c) < 0x80; })) {
            return out;
        }
        out += '\n';
    }
    out += index::lower(doctext::plain_text(bytes));
    return out;
}

bool skipped(std::string_view path, bool whole_profile) {
    const std::string low = index::lower(path);
    for (const std::string_view folder : {"\\.git\\", "\\node_modules\\", "\\$recycle.bin\\"}) {
        if (low.find(folder) != std::string::npos) {
            return true;
        }
    }
    return whole_profile && low.find("\\appdata\\") != std::string::npos;
}

} // namespace wincpp::content
