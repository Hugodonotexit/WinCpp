// The Users page and the App history page without Windows: adding processes up by account, and the minute-by-minute
// log of what the machine was busy with (its file format included).
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "procs.h"

namespace wincpp::taskmgr {

/// Users: one row per account, its processes added up. Processes whose account is not known (protected ones)
/// go under `system_word`.
std::vector<Row> user_rows(std::span<const Proc> procs, std::wstring_view system_word, wchar_t point);
/// The processes behind one row of user_rows (`user_key` is that row's key), for showing them under it: the
/// name set in a little, no count, then the same columns. Their keys start with "userproc:".
std::vector<Row> user_process_rows(std::span<const Proc> procs, std::wstring_view user_key, std::wstring_view system_word, wchar_t point);
/// Whether a row is one of user_process_rows.
bool is_user_process(const Row& row) noexcept;
/// Puts under every row of `rows` whose key is in `open` the rows `under` gives for it, in the order it gives them.
void open_rows(std::vector<Row>& rows, std::span<const std::wstring> open, const std::function<std::vector<Row>(const Row&)>& under);

/// One minute of the machine, averaged.
struct Minute {
    std::int64_t time = 0; // the minute's end, seconds since 1970 UTC
    float cpu = 0;         // percent
    float memory = 0;      // percent
    double disk = 0;       // bytes per second, all processes
    std::wstring top;      // the program that used the most processor time in the minute
    bool operator==(const Minute&) const = default;
};

/// Collects a reading a second and hands out a Minute after every sixty.
class MinuteMeter {
public:
    std::optional<Minute> add(float cpu, float memory, std::span<const Proc> procs, std::int64_t now);

private:
    int seconds_ = 0;
    double cpu_ = 0, memory_ = 0, disk_ = 0;
    std::unordered_map<std::wstring, double> by_name_; // processor percent-seconds per program
};

// ---- the log file: a header line with the format's version, then a line a minute, fields split by tabs ----

inline constexpr std::string_view kLogHeader = "wincpp-taskmgr-history 1\n";
/// At most a week is kept.
inline constexpr std::size_t kLogLimit = 7 * 24 * 60;

/// One line with its line end, for appending.
std::string log_line(const Minute& minute);
/// The whole file for these minutes.
std::string write_log(std::span<const Minute> minutes);
/// The last `limit` minutes of a file, oldest first. Lines that do not parse are skipped. No value when the
/// file is of a version this program does not know: it must then be left alone. An empty file is an empty log.
std::optional<std::vector<Minute>> read_log(std::string_view bytes, std::size_t limit = kLogLimit);

/// App history: newest first. `time_text` turns a Minute's time into the user's local date and time.
std::vector<Row> history_rows(std::span<const Minute> minutes, const std::function<std::wstring(std::int64_t)>& time_text, wchar_t point);

} // namespace wincpp::taskmgr
