#include <wincpp/doctext.h>

#include <array>
#include <cstdint>
#include <cstring>

#include <windows.h>

#include <wincpp/index.h>
#include <wincpp/utf16.h>

namespace wincpp::doctext {

namespace {

// ---- inflate: every read and every copy is checked, since the input is whatever file lies on the disk ----

struct Bits {
    std::string_view in;
    std::size_t at = 0;
    std::uint32_t hold = 0;
    int count = 0;
    bool bad = false; // the input ended early

    std::uint32_t take(int need) { // at most 16
        while (count < need) {
            if (at >= in.size()) {
                bad = true;
                return 0;
            }
            hold |= static_cast<std::uint32_t>(static_cast<unsigned char>(in[at++])) << count;
            count += 8;
        }
        const std::uint32_t value = hold & ((1U << need) - 1);
        hold >>= need;
        count -= need;
        return value;
    }
};

constexpr int kMaxBits = 15, kMaxLit = 288, kMaxDist = 30;

struct Huffman {
    std::array<std::uint16_t, kMaxBits + 1> count{};
    std::array<std::uint16_t, kMaxLit> symbol{};
};

/// False for lengths no code can have (more codes of a length than fit).
bool build(Huffman& h, const std::uint8_t* lengths, int n) {
    h.count.fill(0);
    for (int i = 0; i < n; ++i) {
        ++h.count[lengths[i]];
    }
    int left = 1;
    for (int len = 1; len <= kMaxBits; ++len) {
        left = (left << 1) - h.count[len];
        if (left < 0) {
            return false;
        }
    }
    std::array<std::uint16_t, kMaxBits + 2> offset{};
    for (int len = 1; len <= kMaxBits; ++len) {
        offset[len + 1] = static_cast<std::uint16_t>(offset[len] + h.count[len]);
    }
    for (int i = 0; i < n; ++i) {
        if (lengths[i] != 0) {
            h.symbol[offset[lengths[i]]++] = static_cast<std::uint16_t>(i);
        }
    }
    return true;
}

/// The next symbol, or -1 when the bits match no code.
int decode(Bits& bits, const Huffman& h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= kMaxBits; ++len) {
        code |= static_cast<int>(bits.take(1));
        const int count = h.count[len];
        if (code - count < first) {
            return h.symbol[static_cast<std::size_t>(index + (code - first))];
        }
        index += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return -1;
}

bool codes(Bits& bits, std::string& out, std::size_t max, const Huffman& lit, const Huffman& dist) {
    static constexpr std::uint16_t kLenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static constexpr std::uint8_t kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static constexpr std::uint16_t kDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static constexpr std::uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    for (;;) {
        int symbol = decode(bits, lit);
        if (symbol < 0 || bits.bad) {
            return false;
        }
        if (symbol < 256) {
            if (out.size() >= max) {
                return false;
            }
            out.push_back(static_cast<char>(symbol));
            continue;
        }
        if (symbol == 256) {
            return true;
        }
        symbol -= 257;
        if (symbol >= 29) {
            return false;
        }
        const std::size_t length = kLenBase[symbol] + bits.take(kLenExtra[symbol]);
        const int far_code = decode(bits, dist);
        if (far_code < 0 || far_code >= kMaxDist) {
            return false;
        }
        const std::size_t back = kDistBase[far_code] + bits.take(kDistExtra[far_code]);
        if (bits.bad || back > out.size() || length > max - out.size()) {
            return false;
        }
        for (std::size_t i = 0, from = out.size() - back; i < length; ++i) {
            out.push_back(out[from + i]); // may run into what it has just written: that is how a run is stored
        }
    }
}

bool dynamic_tables(Bits& bits, Huffman& lit, Huffman& dist) {
    static constexpr std::uint8_t kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
    const int nlit = static_cast<int>(bits.take(5)) + 257, ndist = static_cast<int>(bits.take(5)) + 1, ncode = static_cast<int>(bits.take(4)) + 4;
    if (nlit > 286 || ndist > kMaxDist) {
        return false;
    }
    std::array<std::uint8_t, kMaxLit + kMaxDist + 2> lengths{};
    for (int i = 0; i < ncode; ++i) {
        lengths[kOrder[i]] = static_cast<std::uint8_t>(bits.take(3));
    }
    Huffman meta;
    if (!build(meta, lengths.data(), 19)) {
        return false;
    }
    lengths.fill(0);
    for (int i = 0; i < nlit + ndist;) {
        const int symbol = decode(bits, meta);
        if (symbol < 0 || bits.bad) {
            return false;
        }
        if (symbol < 16) {
            lengths[static_cast<std::size_t>(i++)] = static_cast<std::uint8_t>(symbol);
            continue;
        }
        std::uint8_t value = 0;
        int repeat = 0;
        if (symbol == 16) {
            if (i == 0) {
                return false;
            }
            value = lengths[static_cast<std::size_t>(i - 1)];
            repeat = 3 + static_cast<int>(bits.take(2));
        } else if (symbol == 17) {
            repeat = 3 + static_cast<int>(bits.take(3));
        } else {
            repeat = 11 + static_cast<int>(bits.take(7));
        }
        if (i + repeat > nlit + ndist) {
            return false;
        }
        while (repeat-- > 0) {
            lengths[static_cast<std::size_t>(i++)] = value;
        }
    }
    return !bits.bad && lengths[256] != 0 && build(lit, lengths.data(), nlit) && build(dist, lengths.data() + nlit, ndist);
}

std::optional<std::size_t> le(std::string_view d, std::size_t at, std::size_t n) {
    if (at > d.size() || n > d.size() - at) {
        return std::nullopt;
    }
    std::size_t value = 0;
    for (std::size_t i = n; i-- > 0;) {
        value = (value << 8) | static_cast<unsigned char>(d[at + i]);
    }
    return value;
}

bool ends_with_any_case(std::string_view text, std::string_view end) {
    if (text.size() < end.size()) {
        return false;
    }
    for (std::size_t i = 0; i < end.size(); ++i) {
        const char c = text[text.size() - end.size() + i];
        if ((c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c) != end[i]) {
            return false;
        }
    }
    return true;
}

std::string from_code_page(std::string_view bytes, UINT page) {
    if (bytes.empty() || bytes.size() > static_cast<std::size_t>(INT_MAX)) {
        return {};
    }
    std::wstring wide(bytes.size(), L'\0'); // one unit per byte at most
    const int n = MultiByteToWideChar(page, 0, bytes.data(), static_cast<int>(bytes.size()), wide.data(), static_cast<int>(wide.size()));
    wide.resize(n > 0 ? static_cast<std::size_t>(n) : 0);
    return to_utf8(wide);
}

} // namespace

Kind kind_of(std::string_view path) {
    for (const std::string_view end : {".docx", ".xlsx", ".pptx"}) {
        if (ends_with_any_case(path, end)) {
            return Kind::ooxml;
        }
    }
    for (const std::string_view end : {".pdf", ".doc", ".xls", ".ppt"}) {
        if (ends_with_any_case(path, end)) {
            return Kind::filter;
        }
    }
    return Kind::plain;
}

std::optional<std::string> inflate(std::string_view packed, std::size_t max) {
    Bits bits{packed};
    std::string out;
    Huffman lit, dist;
    for (bool last = false; !last;) {
        last = bits.take(1) != 0;
        const std::uint32_t type = bits.take(2);
        if (bits.bad) {
            return std::nullopt;
        }
        if (type == 0) { // stored
            bits.hold = 0;
            bits.count = 0;
            const auto length = le(packed, bits.at, 2), check = le(packed, bits.at + 2, 2);
            if (!length || !check || (*length ^ *check) != 0xFFFF || *length > packed.size() - bits.at - 4 || *length > max - out.size()) {
                return std::nullopt;
            }
            out.append(packed.substr(bits.at + 4, *length));
            bits.at += 4 + *length;
        } else if (type == 1) { // the fixed codes
            std::array<std::uint8_t, kMaxLit> lengths{};
            for (int i = 0; i < kMaxLit; ++i) {
                lengths[static_cast<std::size_t>(i)] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            }
            build(lit, lengths.data(), kMaxLit);
            lengths.fill(5);
            build(dist, lengths.data(), kMaxDist);
            if (!codes(bits, out, max, lit, dist)) {
                return std::nullopt;
            }
        } else if (type == 2) {
            if (!dynamic_tables(bits, lit, dist) || !codes(bits, out, max, lit, dist)) {
                return std::nullopt;
            }
        } else {
            return std::nullopt;
        }
    }
    return out;
}

void strip_tags(std::string_view xml, std::string& out) {
    std::size_t at = 0;
    bool first = true;
    while (at <= xml.size()) {
        const std::size_t next = std::min(xml.find('<', at), xml.size());
        std::string_view piece = xml.substr(at, next - at), tag;
        at = next + 1;
        if (!first) {
            const std::size_t close = piece.find('>');
            tag = piece.substr(0, close);
            piece = close == std::string_view::npos ? std::string_view() : piece.substr(close + 1);
        }
        first = false;
        if (tag == "/w:p" || tag == "/a:p" || tag == "/si" || tag == "w:tab/" || tag == "w:br/") {
            out += '\n';
        }
        while (!piece.empty()) {
            const std::size_t amp = piece.find('&');
            out.append(piece.substr(0, amp));
            if (amp == std::string_view::npos) {
                break;
            }
            piece.remove_prefix(amp);
            static constexpr std::pair<std::string_view, char> kNamed[] = {{"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}, {"&amp;", '&'}};
            bool known = false;
            for (const auto& [name, letter] : kNamed) {
                if (piece.starts_with(name)) {
                    out += letter;
                    piece.remove_prefix(name.size());
                    known = true;
                    break;
                }
            }
            if (!known) {
                out += '&';
                piece.remove_prefix(1);
            }
        }
    }
}

std::optional<std::string> ooxml_text(std::string_view zip) {
    const std::size_t end = zip.rfind("PK\x05\x06");
    if (end == std::string_view::npos) {
        return std::nullopt;
    }
    const auto count = le(zip, end + 10, 2);
    auto at = le(zip, end + 16, 4);
    if (!count || !at) {
        return std::nullopt;
    }
    std::string out;
    for (std::size_t i = 0; i < *count; ++i) {
        const auto method = le(zip, *at + 10, 2), size = le(zip, *at + 20, 4), name_length = le(zip, *at + 28, 2);
        const auto extra = le(zip, *at + 30, 2), comment = le(zip, *at + 32, 2), local = le(zip, *at + 42, 4);
        if (!method || !size || !name_length || !extra || !comment || !local || !le(zip, *at + 46, *name_length)) {
            return std::nullopt;
        }
        const std::string_view name = zip.substr(*at + 46, *name_length);
        *at += 46 + *name_length + *extra + *comment;
        const bool wanted = name == "word/document.xml" || name == "xl/sharedStrings.xml" || (name.starts_with("ppt/slides/slide") && name.ends_with(".xml"));
        if (!wanted) {
            continue;
        }
        const auto local_name = le(zip, *local + 26, 2), local_extra = le(zip, *local + 28, 2);
        if (!local_name || !local_extra) {
            return std::nullopt;
        }
        const std::size_t start = *local + 30 + *local_name + *local_extra;
        if (!le(zip, start, *size) || out.size() >= kMaxText) {
            return std::nullopt;
        }
        const std::string_view raw = zip.substr(start, *size);
        if (*method == 8) {
            const auto xml = inflate(raw, kMaxText - out.size());
            if (!xml) {
                return std::nullopt;
            }
            strip_tags(*xml, out);
        } else if (*method == 0) {
            strip_tags(raw, out);
        } else {
            return std::nullopt;
        }
    }
    return out;
}

std::string plain_text(std::string_view bytes) {
    if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF && static_cast<unsigned char>(bytes[1]) == 0xFE) { // UTF-16, little end first
        std::wstring wide((bytes.size() - 2) / 2, L'\0');
        std::memcpy(wide.data(), bytes.data() + 2, wide.size() * 2);
        return to_utf8(wide);
    }
    if (bytes.substr(0, 8192).find('\0') != std::string_view::npos) {
        return {}; // a program, a picture, an archive
    }
    if (bytes.starts_with("\xEF\xBB\xBF")) {
        bytes.remove_prefix(3);
    }
    if (bytes.empty() || bytes.size() > static_cast<std::size_t>(INT_MAX)) {
        return {};
    }
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), static_cast<int>(bytes.size()), nullptr, 0) > 0) {
        return std::string(bytes);
    }
    std::string out = from_code_page(bytes, CP_ACP);
    if (GetACP() != 1251) {
        out += '\n';
        out += from_code_page(bytes, 1251);
    }
    return out;
}

} // namespace wincpp::doctext
