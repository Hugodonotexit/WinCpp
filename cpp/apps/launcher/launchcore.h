// The Alt+Space card without Windows: which rows a typed text gives (programs of the Start Menu, a calculated value,
// files from the index servers), how a path is shown, and where the rows lie.
#pragma once
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace wincpp::launcher {

inline constexpr std::size_t kMaxRows = 7;
/// The card in logical pixels.
inline constexpr int kWidth = 680, kInputHeight = 64, kRowHeight = 52, kFootHeight = 34, kPad = 8;

enum class Kind { program, calc, file, run, mod };
struct Item {
    Kind kind = Kind::file;
    std::wstring title, detail; // the two lines of a row
    std::wstring target;        // what Enter opens; for calc the value to copy
    bool operator==(const Item&) const = default;
};

/// A Start Menu shortcut.
struct Program {
    std::wstring name, path; // "Notepad", "C:\...\Notepad.lnk"
    bool operator==(const Program&) const = default;
};

/// A path as a row shows it: the file's name (a shortcut without ".lnk") and its folder.
std::pair<std::wstring, std::wstring> labels(std::wstring_view path);
/// The shortcut files among `paths` as programs, one per name (the first wins), without uninstallers.
std::vector<Program> programs_from(std::span<const std::wstring> paths);
/// The programs whose name holds every word: an exact name first, then names that start with the first word, then
/// the shorter ones. `words` are lower case.
std::vector<Program> match_programs(std::span<const Program> programs, std::span<const std::string> words, std::size_t max);
/// A row with the value of `typed` when it is arithmetic ("2+2", "sqrt(2)"), not a plain number or a word.
std::optional<Item> calc_item(std::wstring_view typed);
/// The rows of the card: the calculation, then programs, then files; a file that a program row already opens is
/// left out. At most kMaxRows.
std::vector<Item> merge(std::optional<Item> calc, std::span<const Program> programs, std::span<const std::wstring> files);

/// The card's height for that many rows.
int card_height(std::size_t rows) noexcept;
/// The row at `y` from the card's top.
std::optional<std::size_t> row_at(int y, std::size_t rows) noexcept;
/// The picked row after an arrow key; wraps around.
std::size_t move_selection(std::size_t selected, int delta, std::size_t rows) noexcept;

} // namespace wincpp::launcher
