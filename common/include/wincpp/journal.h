// The change journal, one file per installed component. Every change to Windows is written down, old state first,
// BEFORE it is made; uninstall plays the file back newest first. A target already in the journal is not recorded again,
// so its first line keeps the original and an update adds nothing.
//
// The file is UTF-8, one record per line, fields separated by a tab (%09, %0A, %0D and %25 escape tab, LF, CR and %):
//   wincpp-journal <version>              first line
//   reg  <key> <name> -                   the value did not exist: undo deletes it
//   reg  <key> <name> <type> <hex data>   undo writes these bytes back
//   key  <key>                            the key did not exist: undo deletes it if it is empty
//   svc  <name> <mode>                    undo sets this start mode
//   file <path>                           a file we put there: undo deletes it
//   dir  <path>                           a folder we created: undo removes it if it is empty
//   task <path> on|off                    a scheduled task's enabled flag before: undo sets it
//   newtask <path>                        a scheduled task we created: undo deletes it
//   mpx  path|proc <value>                a Defender exclusion we added: undo removes it
//   block <file> <begin> <end>            a marked block we added to a text file: undo cuts it out
// A last line without its line end was cut off by a crash before the change it describes: it is ignored.
#pragma once
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include <wincpp/defender.h>
#include <wincpp/registry.h>
#include <wincpp/result.h>
#include <wincpp/services.h>
#include <wincpp/tasks.h>

namespace wincpp::journal {

inline constexpr int kVersion = 1;

struct RegEntry {
    std::wstring key, name;
    std::optional<RegValue> old;
    bool operator==(const RegEntry&) const = default;
};
struct KeyEntry {
    std::wstring key;
    bool operator==(const KeyEntry&) const = default;
};
struct SvcEntry {
    std::wstring name;
    StartMode mode = StartMode::demand;
    bool operator==(const SvcEntry&) const = default;
};
struct FileEntry {
    std::wstring path;
    bool operator==(const FileEntry&) const = default;
};
struct DirEntry {
    std::wstring path;
    bool operator==(const DirEntry&) const = default;
};
struct TaskEntry {
    std::wstring path;
    bool enabled = true;
    bool operator==(const TaskEntry&) const = default;
};
struct NewTaskEntry {
    std::wstring path;
    bool operator==(const NewTaskEntry&) const = default;
};
struct DefenderEntry {
    defender::Kind kind = defender::Kind::path;
    std::wstring value;
    bool operator==(const DefenderEntry&) const = default;
};
struct BlockEntry {
    std::wstring file, begin, end; // the markers are whole lines of the file
    bool operator==(const BlockEntry&) const = default;
};
using Entry = std::variant<RegEntry, KeyEntry, SvcEntry, FileEntry, DirEntry, TaskEntry, NewTaskEntry, DefenderEntry, BlockEntry>;

/// The record without its line end. No value when it could not be read back the same (then the change must not be made).
std::optional<std::string> to_line(const Entry& entry);
std::optional<Entry> parse_line(std::string_view line);
/// Both describe the same value, key, service or path: the later one is not recorded.
bool same_target(const Entry& a, const Entry& b) noexcept;

struct Parsed {
    std::vector<Entry> entries; // oldest first
    std::size_t valid_bytes = 0; // the header and the complete records; a cut-off tail lies behind
};
/// Refuses the whole journal when the version is not ours or a record is damaged. `where` names the file in the message.
Result<Parsed> parse(std::string_view text, std::wstring_view where);

/// Undoes one record. What is already as it was (a value or a file that is gone) is not an error.
Result<void> restore(const Entry& entry);

class Journal {
public:
    /// Opens or creates the journal file and its folder; an existing one must be readable.
    static Result<Journal> open(std::filesystem::path file);

    const std::filesystem::path& file() const noexcept { return file_; }
    Result<std::vector<Entry>> entries() const;

    Result<void> set_reg(std::wstring_view key, std::wstring_view name, const RegValue& value);
    Result<void> set_service(std::wstring_view name, StartMode mode);
    /// Creates the folder and the missing ones above it.
    Result<void> make_dir(const std::filesystem::path& dir);
    /// Copies `from` over `to`.
    Result<void> put_file(const std::filesystem::path& from, const std::filesystem::path& to);
    Result<void> set_task_enabled(std::wstring_view path, bool on);
    Result<void> add_weekly_task(const tasks::Weekly& task);
    Result<void> add_system_task(const tasks::AtLogon& task);
    Result<void> add_user_logon_task(const tasks::AtLogon& task);
    Result<void> add_defender_exclusion(defender::Kind kind, std::wstring_view value);
    /// Appends the block to the file; does nothing when a block with this begin marker is already in it.
    Result<void> add_text_block(const std::filesystem::path& file, std::string_view begin, std::string_view body, std::string_view end);

    /// Deletes a journal that holds no record (nothing was changed), so that it does not count as "applied".
    void discard_if_empty();

    /// Puts everything back, newest first. The file is deleted only when every record was restored, so a retry can finish.
    Result<void> undo();

private:
    explicit Journal(std::filesystem::path file) : file_(std::move(file)) {}
    Result<void> record(const Entry& entry);

    std::filesystem::path file_;
};

} // namespace wincpp::journal
