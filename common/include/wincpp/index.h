// The file-name index of one NTFS drive, as the search server keeps it in memory: one slot per MFT record number
// with the parent's number and the name. Filled from the drive's change journal (USN records), asked with the
// typed words, saved as a snapshot between runs. It touches no drive and no file: the tests feed it bytes.
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <wincpp/result.h>

namespace wincpp::index {

inline constexpr std::uint64_t kRecordMask = (1ULL << 48) - 1; // a file reference without its sequence number
inline constexpr std::size_t kMaxRecords = 1U << 28;          // absurd record numbers are ignored, not allocated for
inline constexpr std::size_t kShown = 100;                    // paths in one answer
inline constexpr std::uint32_t kSnapshotVersion = 1;

/// What changed, in a USN record's reason bits.
inline constexpr std::uint32_t kReasonCreate = 0x100, kReasonDelete = 0x200, kReasonRenameNew = 0x2000;

struct Change {
    std::uint64_t file = 0, parent = 0; // file references
    std::uint32_t reason = 0;
    std::string name; // UTF-8
};
/// The USN_RECORD_V2 entries of one reply of FSCTL_ENUM_USN_DATA or FSCTL_READ_USN_JOURNAL. The reply's first
/// eight bytes are the next position, which is the value; nothing for a reply shorter than that. Reading stops at
/// the first record that does not fit its buffer or is not version 2.
std::optional<std::uint64_t> usn_records(std::span<const std::uint8_t> reply, const std::function<void(const Change&)>& each);

struct Hits {
    std::vector<std::string> paths; // ranked, at most kShown
    std::size_t total = 0;
};

class Index {
public:
    /// A new record, or a new name or parent for a known one. Ignored: a record number past kMaxRecords, an empty
    /// name, a name longer than 65535 bytes.
    void insert(std::uint64_t file, std::uint64_t parent, std::string_view name);
    void remove(std::uint64_t file);
    /// A journal change: a delete removes, anything else inserts.
    void apply(const Change& change);

    std::size_t live() const noexcept { return live_; }
    struct Entry {
        std::uint32_t parent = 0;
        std::string_view name;
    };
    std::optional<Entry> get(std::uint32_t record) const noexcept;
    /// "C:\dir\name"; the walk up ends after 256 names, so a loop in a damaged index cannot hang it.
    std::string path(std::uint32_t record, char drive) const;

    /// Files whose name contains every word, without regard to case. `words` must be lower case and not empty.
    /// Ranked: Start Menu shortcuts, other shortcuts, programs, then the rest; inside a group an exact name, then a
    /// name that starts with the first word; Windows' component stores last; shorter paths first.
    Hits query(std::span<const std::string> words, char drive) const;

    /// Every file under `folder` (lower case, with its trailing backslash, on this drive) whose extension is one of
    /// `extensions` (lower case), for a search inside files. Stops when the paths together pass `max_bytes`; the
    /// total then still counts all of them.
    Hits files_under(std::string_view folder, std::span<const std::string> extensions, char drive, std::size_t max_bytes) const;

    /// Drops the room growth left over; once after the first scan.
    void shrink();

    /// The whole index with the journal position it is consistent with.
    std::vector<std::uint8_t> snapshot(std::uint64_t journal_id, std::int64_t usn) const;
    struct Loaded;
    /// The inverse. An error for anything that is not a fully consistent snapshot of a version known here.
    static Result<Loaded> load(std::span<const std::uint8_t> bytes);

private:
    struct Slot {
        std::uint32_t parent = 0, offset = 0;
        std::uint16_t length = 0; // 0: unused
        std::uint16_t kind = 0;   // what the name holds beyond plain ASCII: worked out when it comes in, not stored
    };
    std::string_view name_of(const Slot& slot) const noexcept { return std::string_view(names_).substr(slot.offset, slot.length); }
    void compact();

    std::vector<Slot> slots_;
    std::string names_;       // every name, one after the other
    std::size_t live_ = 0;
    std::size_t garbage_ = 0; // bytes of names_ that belong to removed or renamed entries
};

struct Index::Loaded {
    Index index;
    std::uint64_t journal_id = 0;
    std::int64_t usn = 0;
};

/// An answer as it travels over the pipe: the total on the first line, then a path per line. Paths with control
/// characters are left out, since a line break in a name would read as two paths.
std::string to_reply(const Hits& hits);
/// The inverse; an error for a first line that is no number.
Result<Hits> from_reply(std::string_view text);

/// The typed text as lower-case words.
std::vector<std::string> split_words(std::string_view typed);
/// Lower case, also outside ASCII.
std::string lower(std::string_view utf8);
/// Whether `name` contains the lower-case `word`, without regard to case.
bool contains_word(std::string_view name, std::string_view word);
/// Ranks paths from several drives as one answer would be ranked.
void sort_ranked(std::vector<std::string>& paths, std::span<const std::string> words);

} // namespace wincpp::index
