// Packs files and folders into a ZIP archive and unpacks one: small files are read and compressed on every core at once, big ones
// are compressed while they are written. The layout of the archive is made by functions that touch no file, so the
// tests can check it byte by byte.
#pragma once
#include <atomic>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <windows.h>

namespace wincpp::files::zip {

/// One file or folder as the archive lists it.
struct Entry {
    std::string name;             // UTF-8 with forward slashes; a folder's ends with one
    std::uint32_t crc = 0;
    std::uint64_t packed = 0, size = 0;
    std::uint64_t offset = 0;     // of its local header in the archive
    std::uint16_t method = 0;     // 0 stored, 8 deflated
    std::uint16_t time = 0, date = 0; // as MS-DOS counts them
    std::uint32_t attributes = 0; // of the file in Windows
    std::uint16_t flags = 0;      // as read from an archive: bit 0 encrypted, bit 11 the name is UTF-8
};

inline constexpr std::uint64_t kWide = 0xFFFFFFFFULL; // a size or place from here on needs the ZIP64 fields

/// What stands before an entry's bytes. `wide`: with room for sizes past 4 GB whatever the sizes are, for an entry
/// whose sizes are filled in after its bytes are written.
std::vector<std::uint8_t> local_header(const Entry& entry, bool wide);
/// The list at the end of the archive, which starts at `at`: every entry, then the closing records (the ZIP64
/// ones too when there are more than 65,534 entries or the archive passes 4 GB).
std::vector<std::uint8_t> directory(std::span<const Entry> entries, std::uint64_t at);

/// How far the work is, written by it and read by whoever shows it. `cancel` stops it at the next piece.
struct Progress {
    std::atomic<std::uint64_t> total{0}, done{0}; // bytes of the files, unpacked; `total` is 0 until they are counted
    std::atomic<bool> cancel{false};
    std::uint64_t most = 0; // more bytes than this end it as `cancel` does; 0: no limit. For archives from strangers
};
/// How long the rest takes at the pace so far, in seconds; nothing while that would be a guess.
std::optional<std::uint64_t> seconds_left(std::uint64_t done, std::uint64_t total, std::uint64_t elapsed_ms) noexcept;

/// Packs `names` of `folder`, folders with everything inside them, into the new file `zip`. 0, or the Windows
/// error code of what went wrong; a half-written archive is deleted. A file that is the archive itself is left out.
/// ERROR_CANCELLED when `progress` was told to stop.
DWORD pack(const std::wstring& folder, std::span<const std::wstring> names, const std::wstring& zip, Progress* progress = nullptr);

/// Where an archive's list is, as its closing records say.
struct End {
    std::uint64_t at = 0, size = 0, entries = 0;
};
/// Read from the archive's last bytes, `tail`, which start at `tail_at` in the file. Nothing when they hold no
/// closing record, or a ZIP64 one that lies before them.
std::optional<End> end_of(std::span<const std::uint8_t> tail, std::uint64_t tail_at);
/// The entries of the list, `count` of them. Nothing for bytes that are no such list. A name that is not UTF-8
/// is read in the code page old ZIP programs wrote.
std::optional<std::vector<Entry>> entries_of(std::span<const std::uint8_t> list, std::uint64_t count);
/// An entry's place under the folder it is unpacked into, with backslashes and without one at the end. Nothing for
/// a name that would leave that folder ("..", a drive, a path from the root) or that Windows cannot have as a file
/// (its reserved characters and device names).
std::optional<std::wstring> place_of(std::string_view name);

/// Unpacks the archive `zip` into the folder `into`, which is there already, on every core at once. 0, or the
/// Windows error code of what went wrong: ERROR_FILE_CORRUPT for an archive that is none or is damaged,
/// ERROR_INVALID_NAME for an entry that would land outside `into` (nothing is written then), ERROR_NOT_SUPPORTED
/// for a password or a way of packing other than "stored" and "deflated", ERROR_CRC for bytes that do not match
/// their checksum. ERROR_CANCELLED when `progress` was told to stop. What was unpacked before an error stays.
DWORD unpack(const std::wstring& zip, const std::wstring& into, Progress* progress = nullptr);

} // namespace wincpp::files::zip
