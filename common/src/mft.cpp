#include <wincpp/mft.h>

#include <cstdio>
#include <cstring>

namespace wincpp::mft {

namespace {

/// Little-endian integer of `n` bytes at `o`; false when the bytes are not all there.
bool rd(std::span<const std::uint8_t> b, std::size_t o, std::size_t n, std::uint64_t& out) noexcept {
    if (n > 8 || o > b.size() || n > b.size() - o) {
        return false;
    }
    std::uint64_t v = 0;
    for (std::size_t i = n; i-- > 0;) {
        v = (v << 8) | b[o + i];
    }
    out = v;
    return true;
}

constexpr std::uint64_t kEnd = 0xFFFF'FFFF; // the attribute list terminator
constexpr std::uint64_t kFileName = 0x30, kData = 0x80;
constexpr int kMaxDepth = 128; // also breaks parent cycles in a damaged table

} // namespace

std::optional<std::vector<Run>> decode_runs(std::span<const std::uint8_t> bytes) {
    std::vector<Run> runs;
    std::size_t p = 0;
    std::int64_t lcn = 0;
    while (p < bytes.size() && bytes[p] != 0) {
        const std::size_t ln = bytes[p] & 15u, on = bytes[p] >> 4;
        if (ln > 8 || on > 8) {
            return std::nullopt; // the fields are at most 8 bytes; a damaged run list says nothing usable
        }
        std::uint64_t clusters = 0, off = 0;
        if (!rd(bytes, p + 1, ln, clusters) || !rd(bytes, p + 1 + ln, on, off)) {
            return std::nullopt;
        }
        if (on == 0) {
            runs.push_back(Run{0, clusters}); // sparse
        } else {
            const unsigned shift = 64 - 8 * static_cast<unsigned>(on);
            const std::int64_t delta = static_cast<std::int64_t>(off << shift) >> shift; // sign-extended
            if ((delta > 0 && lcn > INT64_MAX - delta) || (delta < 0 && lcn < INT64_MIN - delta)) {
                return std::nullopt;
            }
            lcn += delta;
            if (lcn < 0) {
                return std::nullopt;
            }
            runs.push_back(Run{static_cast<std::uint64_t>(lcn), clusters});
        }
        p += 1 + ln + on;
    }
    return runs;
}

bool fixup(std::span<std::uint8_t> b) {
    if (b.size() < 8 || std::memcmp(b.data(), "FILE", 4) != 0) {
        return false;
    }
    std::uint64_t uo = 0, uc = 0;
    rd(b, 4, 2, uo);
    rd(b, 6, 2, uc);
    if (uo + 2 > b.size()) {
        return false;
    }
    const std::uint8_t seq0 = b[uo], seq1 = b[uo + 1];
    for (std::size_t i = 1; i < uc; ++i) {
        const std::size_t end = i * 512 - 2;
        if (end + 2 > b.size()) {
            break;
        }
        if (b[end] != seq0 || b[end + 1] != seq1) {
            return false; // torn record
        }
        const std::size_t from = uo + 2 * i;
        if (from + 2 > b.size()) {
            return false;
        }
        b[end] = b[from];
        b[end + 1] = b[from + 1];
    }
    return true;
}

std::optional<std::vector<Run>> data_runs(std::span<const std::uint8_t> b) {
    std::uint64_t o = 0;
    if (!rd(b, 0x14, 2, o)) {
        return std::nullopt;
    }
    for (;;) {
        std::uint64_t type = 0, len = 0, nonres = 0, name_len = 0;
        if (!rd(b, o, 4, type) || !rd(b, o + 4, 4, len) || type == kEnd || len == 0) {
            return std::nullopt;
        }
        if (type == kData && rd(b, o + 8, 1, nonres) && nonres != 0 && rd(b, o + 9, 1, name_len) && name_len == 0) {
            break;
        }
        o += len;
    }
    std::uint64_t runs_at = 0;
    if (!rd(b, o + 0x20, 2, runs_at) || o + runs_at > b.size()) {
        return std::nullopt;
    }
    return decode_runs(b.subspan(o + runs_at));
}

std::optional<Parsed> parse_record(std::span<std::uint8_t> raw) {
    if (!fixup(raw)) {
        return std::nullopt;
    }
    const std::span<const std::uint8_t> b = raw;
    std::uint64_t flags = 0, base = 0, used = 0, o = 0;
    if (!rd(b, 0x16, 2, flags) || !rd(b, 0x20, 8, base) || !rd(b, 0x18, 4, used) || !rd(b, 0x14, 2, o)) {
        return std::nullopt;
    }
    if ((flags & 1) == 0) {
        return std::nullopt; // not in use
    }
    if (used > b.size()) {
        used = b.size();
    }
    Parsed out;
    out.base = base & kRefMask;
    out.record.dir = (flags & 2) != 0;
    bool named = false;
    std::uint64_t name_space = 2; // 2 = DOS (8.3) name
    while (o + 8 <= used) {
        std::uint64_t type = 0, len = 0, nonres = 0;
        if (!rd(b, o, 4, type) || !rd(b, o + 4, 4, len)) {
            return std::nullopt;
        }
        if (type == kEnd || len == 0 || len > used - o) {
            break;
        }
        if (!rd(b, o + 8, 1, nonres)) {
            return std::nullopt;
        }
        if (type == kFileName && nonres == 0) {
            std::uint64_t content = 0, ns = 0, name_len = 0, parent = 0;
            if (!rd(b, o + 0x14, 2, content)) {
                return std::nullopt;
            }
            const std::uint64_t c = o + content;
            if (!rd(b, c, 8, parent) || !rd(b, c + 0x40, 1, name_len) || !rd(b, c + 0x41, 1, ns)) {
                return std::nullopt;
            }
            if (!named || (name_space == 2 && ns != 2)) { // prefer a non-DOS name
                std::wstring name(static_cast<std::size_t>(name_len), L'\0');
                for (std::size_t i = 0; i < name.size(); ++i) {
                    std::uint64_t unit = 0;
                    if (!rd(b, c + 0x42 + 2 * i, 2, unit)) {
                        return std::nullopt;
                    }
                    name[i] = static_cast<wchar_t>(unit);
                }
                out.record.name = std::move(name);
                out.record.parent = static_cast<std::uint32_t>(parent & kRefMask);
                name_space = ns;
                named = true;
            }
        } else if (type == kData) {
            std::uint64_t v = 0;
            if (nonres == 0) {
                if (!rd(b, o + 0x10, 4, v)) {
                    return std::nullopt;
                }
                out.record.logical += v;
            } else {
                std::uint64_t first_vcn = 0, alloc = 0, real = 0;
                if (!rd(b, o + 0x10, 8, first_vcn)) {
                    return std::nullopt;
                }
                if (first_vcn == 0) { // the sizes live in the attribute's first piece only
                    if (!rd(b, o + 0x28, 8, alloc) || !rd(b, o + 0x30, 8, real)) {
                        return std::nullopt;
                    }
                    out.record.alloc += alloc;
                    out.record.logical += real;
                }
            }
        }
        o += len;
    }
    return out;
}

void merge(Records& records, std::uint32_t id, Record record) {
    const auto [it, inserted] = records.try_emplace(id);
    Record& have = it->second;
    if (inserted) {
        have = std::move(record);
        return;
    }
    if (have.name.empty()) {
        have.name = std::move(record.name);
        have.parent = record.parent;
    }
    have.dir = have.dir || record.dir;
    have.alloc += record.alloc;
    have.logical += record.logical;
}

std::unordered_map<std::uint32_t, std::uint64_t> totals(const Records& records, bool logical) {
    std::unordered_map<std::uint32_t, std::uint64_t> total;
    total.reserve(records.size());
    for (const auto& [id, record] : records) {
        const std::uint64_t size = logical ? record.logical : record.alloc;
        if (size == 0 || id == kRoot || id == kBadClus) {
            continue;
        }
        total[id] += size;
        std::uint32_t parent = record.parent;
        for (int depth = 0; depth < kMaxDepth; ++depth) {
            total[parent] += size;
            if (parent == kRoot) {
                break;
            }
            const auto up = records.find(parent);
            if (up == records.end()) {
                break;
            }
            parent = up->second.parent;
        }
    }
    return total;
}

PathOf path_of(const Records& records, std::uint32_t id, wchar_t drive) {
    std::vector<const std::wstring*> parts;
    static const std::wstring unknown = L"?";
    for (int depth = 0; depth < kMaxDepth && id != kRoot; ++depth) {
        const auto it = records.find(id);
        if (it == records.end()) {
            parts.push_back(&unknown);
            break;
        }
        parts.push_back(&it->second.name);
        id = it->second.parent;
    }
    PathOf out;
    out.depth = parts.size();
    out.path = std::wstring(1, drive) + L":\\";
    for (auto it = parts.rbegin(); it != parts.rend(); ++it) {
        if (it != parts.rbegin()) {
            out.path += L'\\';
        }
        out.path += **it;
    }
    return out;
}

std::wstring human_size(std::uint64_t bytes) {
    static constexpr const wchar_t* kUnits[] = {L"B", L"KB", L"MB", L"GB", L"TB"};
    double value = static_cast<double>(bytes);
    std::size_t unit = 0;
    while (value >= 1024.0 && unit < 4) {
        value /= 1024.0;
        ++unit;
    }
    wchar_t text[48] = {};
    std::swprintf(text, std::size(text), L"%.1f %ls", value, kUnits[unit]);
    return text;
}

} // namespace wincpp::mft
