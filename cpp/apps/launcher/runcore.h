// The card's two memories and its Run mode, without Windows: the list of opened files shown while the box is empty,
// the list of lines that were run, what a typed line starts, and what to suggest while typing.
#pragma once
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <wincpp/text.h>

namespace wincpp::launcher::recent {

/// Both lists lie on disk the same way: this line, then one entry a line, newest first.
inline constexpr std::string_view kHead = "wincpp-history 1";
inline constexpr std::size_t kMaxFiles = 30, kMaxRuns = 50, kMaxLine = 2000;

/// Nothing for a file of another version: it is neither shown nor written over.
std::optional<std::vector<std::wstring>> parse(std::string_view text);
std::string format(std::span<const std::wstring> list);
/// Moves `line` to the top (no doubles, any case) and keeps at most `max`.
void remember(std::vector<std::wstring>& list, std::wstring_view line, std::size_t max);
/// False when it was not there.
bool forget(std::vector<std::wstring>& list, std::wstring_view line);

} // namespace wincpp::launcher::recent

namespace wincpp::launcher::run {

/// A typed text that starts with '>' is a line to run, not something to search for.
bool is_run(std::wstring_view typed) noexcept;
/// The line after the '>', trimmed.
std::wstring_view line_of(std::wstring_view typed) noexcept;

struct Command {
    std::wstring file, arguments;
    bool operator==(const Command&) const = default;
};
/// Splits a line the way the Windows Run box does: a quoted first part is the file; an existing path, a web
/// address or a "shell:" / "ms-settings:" address is taken whole (paths may hold spaces); otherwise the first word
/// is the program and the rest its arguments. A bare Control Panel applet ("mmsys.cpl") goes to control.exe, which
/// finds it; opened by name the shell does not.
Command split(std::wstring_view line, const std::function<bool(const std::wstring&)>& exists);
/// Run offers "as administrator" for programs and bare command names, not for addresses and documents.
bool can_admin(std::wstring_view file);

/// A command people type into Run, with what it opens.
struct Known {
    std::wstring_view command;
    Text description;
};
std::span<const Known> known();

/// A line that is a path being typed ("C:\\Us", "\\\\server\\share\\do"): the folder to list, with its last backslash, and
/// the start of the name looked for in it. Nothing for a line that is no path, or that has no folder yet ("C:").
struct PathParts {
    std::wstring folder, start;
    bool operator==(const PathParts&) const = default;
};
std::optional<PathParts> path_parts(std::wstring_view line);
/// The name a program on PATH is typed by: "Notepad.EXE" is "notepad". Empty for what is no program file.
std::wstring program_name(std::wstring_view file);

enum class Source { typed, history, known, program, entry };
/// What only the machine knows, gathered by the card.
struct Around {
    std::span<const std::wstring> programs; // program_name of the exes on PATH and in App Paths
    std::span<const std::wstring> entries;  // full paths in the folder of path_parts; a folder ends with a backslash
};
struct Suggestion {
    std::wstring line;
    Source source = Source::typed;
    std::size_t known = 0; // which of known(), for Source::known
    bool operator==(const Suggestion&) const = default;
};
/// Rows for the typed line, best first: the line itself; history lines and known commands that start with it; those
/// that hold it elsewhere, known commands by their description too. An empty line gives the history, topped up with
/// known commands. A path being typed gets the entries of its folder right after the line itself; a single word gets
/// the programs that start with it, after history and known commands. At most `max`, none twice.
std::vector<Suggestion> suggest(std::wstring_view line, std::span<const std::wstring> history, std::size_t max, const Around& around = {});

} // namespace wincpp::launcher::run
