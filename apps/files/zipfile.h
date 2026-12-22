// Packs files and folders into a ZIP archive: small files are read and compressed on every core at once, big ones
// are compressed while they are written. The layout of the archive is made by functions that touch no file, so the
// tests can check it byte by byte.
#pragma once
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
};

inline constexpr std::uint64_t kWide = 0xFFFFFFFFULL; // a size or place from here on needs the ZIP64 fields

/// What stands before an entry's bytes. `wide`: with room for sizes past 4 GB whatever the sizes are, for an entry
/// whose sizes are filled in after its bytes are written.
std::vector<std::uint8_t> local_header(const Entry& entry, bool wide);
/// The list at the end of the archive, which starts at `at`: every entry, then the closing records (the ZIP64
/// ones too when there are more than 65,534 entries or the archive passes 4 GB).
std::vector<std::uint8_t> directory(std::span<const Entry> entries, std::uint64_t at);

/// Packs `names` of `folder`, folders with everything inside them, into the new file `zip`. 0, or the Windows
/// error code of what went wrong; a half-written archive is deleted. A file that is the archive itself is left out.
DWORD pack(const std::wstring& folder, std::span<const std::wstring> names, const std::wstring& zip);

/// A safe path beneath an extraction folder. Absolute paths, parent traversal, device names and
/// names Windows silently normalizes are rejected.
std::optional<std::wstring> place_of(std::string_view name);

/// Unpacks stored and deflated ZIP/ZIP64 entries. Encrypted and unsupported methods are rejected.
DWORD unpack(const std::wstring& zip, const std::wstring& into);

} // namespace wincpp::files::zip
