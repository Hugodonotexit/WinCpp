// The clipboard history's logic that asks Windows nothing: the list of what was copied, newest first, with its
// limits, and the one line a row shows of a text.
#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace wincpp::clip {

struct Entry {
    std::wstring text;               // a copied text; empty for a picture
    std::vector<std::uint8_t> image; // a copied picture as Windows hands it over (a packed DIB); empty for a text
    int width = 0, height = 0;       // of the picture
    bool pinned = false;             // stays when the list is cleared or grows past its limit
    bool operator==(const Entry&) const = default;
};

/// How much one entry weighs against the limit, in bytes.
std::size_t weight(const Entry& entry) noexcept;

inline constexpr std::size_t kMostEntries = 40;
inline constexpr std::size_t kMostBytes = 96u * 1024 * 1024; // of all entries together
inline constexpr std::size_t kMostOne = 24u * 1024 * 1024;   // of one entry: a larger copy is not kept

class History {
public:
    /// Puts a copy at the top. The same text or picture again moves to the top instead (and stays pinned if it
    /// was). Nothing empty or heavier than kMostOne is kept. Then the oldest that are not pinned go until the
    /// limits hold. False when nothing was added.
    bool add(Entry entry);
    void remove(std::size_t index);
    void toggle_pin(std::size_t index);
    /// Everything that is not pinned goes.
    void clear();
    const std::vector<Entry>& entries() const noexcept { return entries_; }

private:
    std::vector<Entry> entries_; // newest first
};

/// What a row shows of a text: its first characters on one line, runs of spaces and line breaks as one space, and
/// "…" when there was more. At most `most` characters.
std::wstring preview(std::wstring_view text, std::size_t most);

/// A picture as the clipboard holds it: a header, perhaps a colour table, then the rows.
struct Dib {
    int width = 0, height = 0;
    std::size_t bits = 0; // where the rows begin
    bool operator==(const Dib&) const = default;
};
/// Reads the header of a packed DIB that another program put on the clipboard, and checks that the rows it
/// promises are really there: nothing is ever read past the end of `bytes`. Only plain (uncompressed) pictures of
/// up to 16384 pixels a side; nothing for anything else.
std::optional<Dib> read_dib(std::span<const std::uint8_t> bytes) noexcept;

/// Whether a copy may be kept, from what the copying program said with it. Password managers mark their copies:
/// `excluded`: the clipboard holds "ExcludeClipboardContentFromMonitorProcessing"; `may_keep`: the value of
/// "CanIncludeInClipboardHistory" when it is there (0: no).
bool may_keep(bool excluded, const std::uint32_t* may_keep_value) noexcept;

} // namespace wincpp::clip
