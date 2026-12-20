// The Recycle Bin without Explorer: Windows keeps, on every drive, a folder per user with two files for each deleted
// thing: "$I<id>" says where it was, how big and when it went, "$R<id>" is the thing itself. This reads those
// folders, puts a thing back and removes one for good.
#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <wincpp/result.h>

namespace wincpp::files::bin {

/// What an "$I" file says.
struct Info {
    std::uint64_t size = 0;    // bytes; of a folder: all that is in it
    std::uint64_t deleted = 0; // FILETIME
    std::wstring original;     // the full path it had
    bool operator==(const Info&) const = default;
};
/// Both layouts Windows has written: the one with a path of fixed length (Vista to 8.1) and the one that counts
/// its path (10 and later). Nothing for anything else, a path that is cut off, or one that is no full path.
std::optional<Info> parse_info(std::span<const std::uint8_t> bytes);
/// "$RAB12CD.txt" of "$IAB12CD.txt": the file beside it that holds the thing. Nothing for other names.
std::optional<std::wstring> data_name(std::wstring_view info_name);

struct Item {
    std::filesystem::path info, data; // the two files
    Info what;
    bool folder = false;
};
/// The current user's bin folder on every local drive that has one.
std::vector<std::filesystem::path> folders();
/// What lies in one such folder. A record whose thing is gone, or that cannot be read, is left out.
std::vector<Item> list(const std::filesystem::path& folder);
/// Puts the thing back where it was, making the folders above it again; under a free name ("a (2).txt") when
/// something else has taken its place since. The value is where it is now.
Result<std::filesystem::path> restore(const Item& item);
/// Removes the thing for good, read-only files too. A link or junction inside it is removed, never followed.
Result<void> destroy(const Item& item);

} // namespace wincpp::files::bin
