// The programs a one-file installer (wincpp-setup) carries inside itself, as RCDATA resources.
#pragma once
#include <filesystem>
#include <span>
#include <string_view>

#include <wincpp/result.h>

namespace wincpp::installer {

/// One carried program: its file name and the number of its resource.
struct Embedded {
    std::wstring_view name;
    int id;
};

/// Writes each of `names` from this exe's resources into `dir`, which is made when missing. A name the table does
/// not have is an error: the installer would otherwise go on and miss the file later.
Result<void> unpack(std::span<const Embedded> table, std::span<const std::wstring_view> names, const std::filesystem::path& dir);

/// Whether the carried program `name` is another file than `installed`: an older or newer build, or no file at all.
/// A name the table does not have differs from nothing: there is no file to put in its place.
bool carried_differs(std::span<const Embedded> table, std::wstring_view name, const std::filesystem::path& installed);

} // namespace wincpp::installer
