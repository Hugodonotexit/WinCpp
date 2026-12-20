// NTFS MFT reader shared by wincpp-du (console) and wincpp-diskmap (window).
// Everything except scan() works on bytes and needs no Windows call: it is what the tests and the fuzzer exercise.
// shortcuts: a folder's own index size is not counted; 512-byte sectors are assumed for the update sequence.
#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include <wincpp/result.h>

namespace wincpp::mft {

inline constexpr std::uint64_t kRefMask = 0xFFFF'FFFF'FFFF; // a file reference without its sequence number
inline constexpr std::uint32_t kRoot = 5;
inline constexpr std::uint32_t kBadClus = 8; // a sparse file that claims the whole volume

struct Record {
    std::uint32_t parent = 0;
    std::wstring name;
    bool dir = false;
    std::uint64_t alloc = 0; // bytes on disk
    std::uint64_t logical = 0; // bytes of content
};
using Records = std::unordered_map<std::uint32_t, Record>;

struct Run {
    std::uint64_t lcn = 0; // 0 for a sparse run
    std::uint64_t clusters = 0;
    bool operator==(const Run&) const = default;
};

/// Decodes a run list. No value for a truncated list or fields that cannot be decoded.
std::optional<std::vector<Run>> decode_runs(std::span<const std::uint8_t> bytes);

/// Checks the "FILE" magic and undoes the update-sequence fixups. False for garbage or torn records.
bool fixup(std::span<std::uint8_t> record);

/// Data runs of the first unnamed non-resident $DATA of a fixed-up record.
std::optional<std::vector<Run>> data_runs(std::span<const std::uint8_t> record);

struct Parsed {
    std::uint64_t base = 0; // not 0: an extension record holding attributes that did not fit in record `base`
    Record record;
};
/// Parses one raw MFT record (fixes it up in place). No value for unused or damaged records.
std::optional<Parsed> parse_record(std::span<std::uint8_t> record);

/// Adds what a record holds to `records[id]`; extension records are joined with their base this way.
void merge(Records& records, std::uint32_t id, Record record);

/// Bytes under every record (a folder = everything below it). Skips the root's own size and $BadClus.
std::unordered_map<std::uint32_t, std::uint64_t> totals(const Records& records, bool logical);

struct PathOf {
    std::wstring path;
    std::size_t depth = 0; // 1 for an item in the root folder
};
PathOf path_of(const Records& records, std::uint32_t id, wchar_t drive);

/// "1.5 GB"
std::wstring human_size(std::uint64_t bytes);

struct ScanStats {
    std::uint64_t slots = 0; // record slots read
    std::uint64_t with_magic = 0; // of them, with the FILE magic
};
/// Reads the whole MFT of an NTFS volume. Needs administrator rights (a raw volume handle).
Result<Records> scan(wchar_t drive, ScanStats* stats = nullptr);

} // namespace wincpp::mft
