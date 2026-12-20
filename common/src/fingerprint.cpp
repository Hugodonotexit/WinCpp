#include <wincpp/fingerprint.h>

#include <algorithm>
#include <bit>
#include <cstring>

namespace wincpp::fingerprint {

namespace {

std::size_t bit_of(const char* at, std::size_t bits) noexcept {
    const std::uint32_t piece = (static_cast<std::uint32_t>(static_cast<unsigned char>(at[0])) << 16) | (static_cast<std::uint32_t>(static_cast<unsigned char>(at[1])) << 8) |
                                static_cast<std::uint32_t>(static_cast<unsigned char>(at[2]));
    return ((piece * 2654435761U) >> 7) & (bits - 1); // bits is a power of two
}

bool good_size(std::size_t bytes) noexcept {
    return bytes >= kMinBytes && bytes <= kMaxBytes && std::has_single_bit(bytes);
}

template <typename T>
void put(std::string& out, T value) {
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        out += static_cast<char>((value >> (8 * i)) & 0xFF);
    }
}

template <typename T>
bool take(std::string_view& in, T& value) {
    if (in.size() < sizeof(T)) {
        return false;
    }
    value = 0;
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        value |= static_cast<T>(static_cast<T>(static_cast<unsigned char>(in[i])) << (8 * i));
    }
    in.remove_prefix(sizeof(T));
    return true;
}

} // namespace

std::string make(std::string_view text) {
    // about a bit per byte of text: a usual text sets a quarter of them, so a phrase of some length is rarely "maybe"
    const std::size_t bytes = std::clamp(std::bit_ceil(text.size() / 8 + 1), kMinBytes, kMaxBytes);
    std::string set(bytes, '\0');
    for (std::size_t i = 0; i + 3 <= text.size(); ++i) {
        const std::size_t bit = bit_of(text.data() + i, bytes * 8);
        set[bit / 8] = static_cast<char>(static_cast<unsigned char>(set[bit / 8]) | (1U << (bit % 8)));
    }
    return set;
}

bool may_hold(std::string_view set, std::string_view phrase) noexcept {
    if (phrase.size() < 3 || !good_size(set.size())) {
        return true;
    }
    for (std::size_t i = 0; i + 3 <= phrase.size(); ++i) {
        const std::size_t bit = bit_of(phrase.data() + i, set.size() * 8);
        if ((static_cast<unsigned char>(set[bit / 8]) & (1U << (bit % 8))) == 0) {
            return false;
        }
    }
    return true;
}

std::optional<Store> parse(std::string_view bytes) {
    if (!bytes.starts_with(kHead)) {
        return std::nullopt;
    }
    bytes.remove_prefix(kHead.size());
    Store out;
    while (!bytes.empty() && out.size() < kMaxEntries) {
        std::uint16_t path = 0, set = 0;
        Entry entry;
        if (!take(bytes, path) || path == 0 || bytes.size() < path) {
            break;
        }
        std::string name(bytes.substr(0, path));
        bytes.remove_prefix(path);
        if (!take(bytes, entry.size) || !take(bytes, entry.written) || !take(bytes, set) || !good_size(set) || bytes.size() < set) {
            break;
        }
        entry.set = bytes.substr(0, set);
        bytes.remove_prefix(set);
        out.insert_or_assign(std::move(name), std::move(entry));
    }
    return out;
}

std::string format(const Store& store) {
    std::string out(kHead);
    std::size_t count = 0;
    for (const auto& [path, entry] : store) {
        if (path.empty() || path.size() > 0xFFFF || !good_size(entry.set.size())) {
            continue;
        }
        if (count >= kMaxEntries || out.size() + path.size() + entry.set.size() + 20 > kMaxStore) {
            break;
        }
        put(out, static_cast<std::uint16_t>(path.size()));
        out += path;
        put(out, entry.size);
        put(out, entry.written);
        put(out, static_cast<std::uint16_t>(entry.set.size()));
        out += entry.set;
        ++count;
    }
    return out;
}

} // namespace wincpp::fingerprint
