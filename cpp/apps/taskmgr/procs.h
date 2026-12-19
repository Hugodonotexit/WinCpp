// The task manager's logic that asks Windows nothing: reading the process snapshot Windows hands over, turning two
// snapshots into rates, and building, filtering and sorting the table rows.
#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace wincpp::taskmgr {

/// One process as a snapshot reports it: totals since the process started.
struct Sample {
    std::uint32_t pid = 0, parent = 0;
    std::wstring name;
    std::uint64_t cpu_time = 0; // kernel + user, in 100 ns
    std::uint64_t memory = 0;   // private working set, bytes
    std::uint64_t commit = 0;   // private bytes
    std::uint64_t io_bytes = 0; // read + written
    std::uint32_t threads = 0, handles = 0;
    bool operator==(const Sample&) const = default;
};

/// Reads the buffer of NtQuerySystemInformation(SystemProcessInformation). Every offset and the name of each entry
/// are checked against the buffer; reading stops at the first entry that does not fit.
std::vector<Sample> parse_snapshot(std::span<const std::byte> buffer);

/// A process with its rates over the last interval.
struct Proc {
    std::uint32_t pid = 0, parent = 0;
    std::wstring name;
    float cpu = 0;   // percent of all cores
    float average = 0; // the same over about the last half minute
    float gpu = 0;   // percent of the graphics card; the window fills it in
    double disk = 0; // bytes per second, read + written
    double net = -1; // bytes per second, received + sent; the window fills it in. Below 0: not measured (no administrator)
    std::uint64_t memory = 0, commit = 0;
    std::uint32_t threads = 0, handles = 0;
    std::wstring path, description; // of the program's file; empty until the window has found them out
    std::wstring user;              // the account it runs as; empty when Windows does not tell
};

/// Remembers the previous snapshot, so that the next one gives rates.
class Tracker {
public:
    /// `elapsed` is the time since the previous call in 100 ns; the first call (and a new process) reports no
    /// rates. The idle process (pid 0) is left out.
    std::vector<Proc> update(std::span<const Sample> samples, std::uint64_t elapsed, unsigned cores);

private:
    struct Last {
        std::uint64_t cpu_time, io_bytes;
        float average;
        std::uint32_t seen;
    };
    std::unordered_map<std::uint32_t, Last> last_;
};

// ---- texts ----
/// `point` is the decimal separator of the user's language.
std::wstring format_cpu(float percent, wchar_t point);
/// "12.3 MB", "1 234 MB" above a thousand.
std::wstring format_memory(std::uint64_t bytes, wchar_t point);
/// Bytes per second as "0.4 MB/s".
std::wstring format_rate(double bytes_per_second, wchar_t point);
/// A description as a file's version resource holds it, made fit for one table cell: no control characters, no
/// spaces around it, at most 120 characters.
std::wstring clean_description(std::wstring_view raw);
/// "chrome.exe" -> "chrome".
std::wstring_view without_exe(std::wstring_view name) noexcept;

// ---- rows ----
struct Row {
    std::wstring key;                // stays the same between refreshes: the selection follows it
    std::vector<std::wstring> cells;
    std::vector<double> sort;        // per column; NaN = sort by the cell's text
    std::vector<std::uint32_t> pids; // the processes behind the row
    std::wstring alias;              // lowered; the search finds the row by it too (the exe name under a description)
    std::wstring icon;               // the file whose icon the row shows; empty for none
};

/// `performance` is no table: it has no columns and no rows.
enum class Page { processes, performance, history, startup, users, details, services, rules, slow, suspect, boost };
struct ColumnInfo {
    const wchar_t* name; // English; the window translates the ones that need it
    int width;
    bool right;
};
std::span<const ColumnInfo> columns(Page page) noexcept;
/// The column a page is sorted by when it opens, and whether largest first.
std::pair<int, bool> default_sort(Page page) noexcept;

/// Details: one row per process.
std::vector<Row> detail_rows(std::span<const Proc> procs, wchar_t point);
/// Processes: one row per program name, its processes added up. The row is called by the file's description
/// when one is known ("Google Chrome"), else by the name without ".exe".
std::vector<Row> process_rows(std::span<const Proc> procs, wchar_t point);

std::wstring lower(std::wstring_view s);
/// Keeps the rows whose first cell or alias contains the lowered query, or one of whose pids is the query.
void filter_rows(std::vector<Row>& rows, std::wstring_view lowered_query);
/// Sorts by the column; rows that compare equal keep a steady order (by key), so the table does not jump.
void sort_rows(std::vector<Row>& rows, std::size_t column, bool descending);

// ---- typing on the list ----
// What Windows' Task Manager does when letters are typed while the list, not the search box, has the keys: they
// go to the search. The search text is the state; these only say how one key changes it.

/// The character a key on the list stands for: letters follow Shift, digits and the space bar are themselves,
/// Backspace and Esc come back as the control characters `typed` knows. Nothing for Tab, Enter, arrows and the rest.
std::optional<wchar_t> key_char(unsigned vk, bool shift) noexcept;
/// The search text after `ch` was typed: a character is added, Backspace takes the last one away, Esc clears it.
/// Nothing when the key changes nothing.
std::optional<std::wstring> typed(std::wstring_view current, wchar_t ch);

/// Ending one of these takes Windows down with it, so the task manager refuses.
bool is_critical(std::wstring_view name, std::uint32_t pid) noexcept;

} // namespace wincpp::taskmgr
