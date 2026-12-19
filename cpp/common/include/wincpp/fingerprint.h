// What a search inside files remembers between searches: for each file read, a small bit set of the three-byte
// pieces of its text. A phrase whose pieces are not all in the set is surely not in the file, so the file is not
// read again. The set never says "it is there": a file that may hold the phrase is still read. No Windows call.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

namespace wincpp::fingerprint {

inline constexpr std::string_view kHead = "wincpp-fingerprints 1\n";
inline constexpr std::size_t kMinBytes = 32, kMaxBytes = 2048, kMaxEntries = 200000, kMaxStore = 64U << 20;

/// The bit set of a text, which must be lowered the way the phrase is. Sized by the text: 32 to 2048 bytes.
std::string make(std::string_view lowered_text);
/// False only when the phrase cannot be in the text `set` was made of. True for a phrase under three bytes and for a
/// set of a wrong size: then the file is read.
bool may_hold(std::string_view set, std::string_view lowered_phrase) noexcept;

struct Entry {
    std::uint64_t size = 0, written = 0; // the file as it was read: another size or time means read it again
    std::string set;
    bool operator==(const Entry&) const = default;
};
using Store = std::unordered_map<std::string, Entry>; // by path, UTF-8, as the index names it

/// Nothing for a file of another version: it is neither used nor written over. A damaged tail is dropped: it is a
/// memory, the files themselves are the truth.
std::optional<Store> parse(std::string_view bytes);
/// Stops at kMaxEntries or kMaxStore.
std::string format(const Store& store);

} // namespace wincpp::fingerprint
