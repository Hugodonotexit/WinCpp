// The file manager without Windows: the rows of a folder and their order, where a path leads up to, the pieces of
// the address bar, what may be a file's name, and the back/forward history of a window.
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <wincpp/text.h>

namespace wincpp::files {

/// "This PC": the list of drives. It has no path, so it is the empty one.
inline constexpr std::wstring_view kThisPc = L"";

struct Entry {
    std::wstring name; // in "This PC": "C:\"
    bool folder = false, hidden = false;
    std::uint64_t size = 0;    // bytes; of a drive: its whole size
    std::uint64_t written = 0; // FILETIME; of a drive: its free bytes
    std::wstring detail;       // of a drive: its label and file system
    bool operator==(const Entry&) const = default;
};

enum class SortBy { name, date, type, size };
/// Folders first, whatever the order; names compare without case and with numbers by value ("2" before "10").
void sort_entries(std::vector<Entry>& entries, SortBy by, bool descending);
/// -1, 0, 1: without case, runs of digits by their value.
int compare_names(std::wstring_view a, std::wstring_view b) noexcept;
/// The rows to show: hidden ones only when asked, and only names that hold `filter` (any case) when one is typed.
std::vector<std::size_t> visible(std::span<const Entry> entries, bool show_hidden, std::wstring_view filter);

/// "txt" of "a.TXT", lower case; empty for a name without one and for ".gitignore".
std::wstring extension_of(std::wstring_view name);
/// The folder above: "C:\Users" of "C:\Users\me", "C:\" of "C:\Users", This PC of "C:\"; for a share
/// "\\server\share" of "\\server\share\dir", and This PC of the share itself. Nothing above This PC.
std::optional<std::wstring> parent_of(std::wstring_view path);
/// `folder` and `name` as one path.
std::wstring join(std::wstring_view folder, std::wstring_view name);
/// The last part, as a tab or title shows it: "me" of "C:\Users\me", "C:\" of "C:\".
std::wstring_view leaf_of(std::wstring_view path) noexcept;
/// What was typed or pasted into the address bar as a path: without quotes and spaces around it, with backslashes,
/// without a trailing one except after a drive, "c:" as "C:\". Nothing for what cannot be a full path.
std::optional<std::wstring> typed_path(std::wstring_view typed);

/// Why `name` cannot be a file's name; nothing when it can.
std::optional<Text> name_problem(std::wstring_view name);
/// `wanted`, or "wanted (2)", "wanted (3)"... : the first that does not exist. The number goes before the extension.
std::wstring free_name(std::wstring_view wanted, const std::function<bool(const std::wstring&)>& exists);

/// "1.5 MB"; empty for a folder.
std::wstring size_text(const Entry& entry);

/// Where a window has been.
class History {
  public:
    explicit History(std::wstring start) : now_(std::move(start)) {}
    const std::wstring& current() const noexcept { return now_; }
    /// Going somewhere new forgets the way forward. Going to where the window already is does nothing.
    void go(std::wstring path);
    bool can_back() const noexcept { return !back_.empty(); }
    bool can_forward() const noexcept { return !forward_.empty(); }
    bool back();
    bool forward();

  private:
    std::wstring now_;
    std::vector<std::wstring> back_, forward_;
};

} // namespace wincpp::files
