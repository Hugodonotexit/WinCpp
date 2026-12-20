#include "clipcore.h"

#include <algorithm>
#include <cstring>

namespace wincpp::clip {

std::size_t weight(const Entry& entry) noexcept {
    return entry.text.size() * sizeof(wchar_t) + entry.image.size();
}

bool History::add(Entry entry) {
    if ((entry.text.empty() && entry.image.empty()) || weight(entry) > kMostOne) {
        return false;
    }
    const auto same = std::find_if(entries_.begin(), entries_.end(), [&entry](const Entry& e) { return e.text == entry.text && e.image == entry.image; });
    if (same != entries_.end()) {
        entry.pinned = same->pinned;
        entries_.erase(same);
    }
    entries_.insert(entries_.begin(), std::move(entry));
    const auto total = [this] {
        std::size_t sum = 0;
        for (const Entry& e : entries_) {
            sum += weight(e);
        }
        return sum;
    };
    while (entries_.size() > kMostEntries || total() > kMostBytes) {
        // the oldest that is not pinned, and never the one that just came
        const auto last = std::find_if(entries_.rbegin(), entries_.rend() - 1, [](const Entry& e) { return !e.pinned; });
        if (last == entries_.rend() - 1) {
            break; // all the others are pinned
        }
        entries_.erase(std::next(last).base());
    }
    return true;
}

void History::remove(std::size_t index) {
    if (index < entries_.size()) {
        entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(index));
    }
}

void History::toggle_pin(std::size_t index) {
    if (index < entries_.size()) {
        entries_[index].pinned = !entries_[index].pinned;
    }
}

void History::clear() {
    std::erase_if(entries_, [](const Entry& e) { return !e.pinned; });
}

std::wstring preview(std::wstring_view text, std::size_t most) {
    std::wstring out;
    bool space = false;
    for (const wchar_t c : text) {
        if (c == L' ' || c == L'\t' || c == L'\r' || c == L'\n' || c == L'\0') {
            space = !out.empty();
            continue;
        }
        if (out.size() + (space ? 1 : 0) >= most) {
            return out + L"\x2026";
        }
        if (space) {
            out += L' ';
            space = false;
        }
        out += c;
    }
    return out;
}

std::optional<Dib> read_dib(std::span<const std::uint8_t> bytes) noexcept {
    // BITMAPINFOHEADER, field by field: the bytes are another program's and are not trusted to be one
    constexpr std::size_t kHeader = 40;
    if (bytes.size() < kHeader) {
        return std::nullopt;
    }
    const auto u32 = [&bytes](std::size_t at) {
        std::uint32_t v = 0;
        std::memcpy(&v, bytes.data() + at, 4);
        return v;
    };
    const auto u16 = [&bytes](std::size_t at) {
        std::uint16_t v = 0;
        std::memcpy(&v, bytes.data() + at, 2);
        return v;
    };
    const std::uint32_t size = u32(0), compression = u32(16), used = u32(32);
    const auto width = static_cast<std::int32_t>(u32(4)), height = static_cast<std::int32_t>(u32(8));
    const std::uint16_t planes = u16(12), depth = u16(14);
    constexpr std::uint32_t kPlain = 0, kMasks = 3; // BI_RGB, BI_BITFIELDS
    const std::int64_t rows = height < 0 ? -static_cast<std::int64_t>(height) : height;
    if (size < kHeader || size > 124 || size > bytes.size() || planes != 1 || width <= 0 || rows <= 0 || width > 16384 || rows > 16384 || (compression != kPlain && compression != kMasks) ||
        (depth != 1 && depth != 4 && depth != 8 && depth != 16 && depth != 24 && depth != 32) || (compression == kMasks && depth != 16 && depth != 32)) {
        return std::nullopt;
    }
    std::uint64_t bits = size;
    if (compression == kMasks && size == kHeader) {
        bits += 12; // three colour masks follow the short header
    }
    const std::uint64_t colours = depth <= 8 ? (used != 0 ? used : 1ULL << depth) : used;
    if (colours > 256) {
        return std::nullopt;
    }
    bits += colours * 4;
    const std::uint64_t stride = ((static_cast<std::uint64_t>(width) * depth + 31) / 32) * 4;
    if (bits + stride * static_cast<std::uint64_t>(rows) > bytes.size()) {
        return std::nullopt;
    }
    return Dib{width, static_cast<int>(rows), static_cast<std::size_t>(bits)};
}

bool may_keep(bool excluded, const std::uint32_t* may_keep_value) noexcept {
    return !excluded && (may_keep_value == nullptr || *may_keep_value != 0);
}

} // namespace wincpp::clip
