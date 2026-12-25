// The kinds of new file the "New" menu offers. Programs name theirs in the registry: a key "ShellNew" under the
// extension, or under the extension's class there, says what the new file holds.
#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wincpp::files {

struct NewKind {
    enum class What { folder, shortcut, empty, copy, data } what = What::empty;
    std::wstring extension; // ".docx"; empty for a folder
    std::wstring label;     // "Microsoft Word Document"
    std::filesystem::path pattern;   // copy: the file it begins as
    std::vector<std::uint8_t> data;  // data: what it begins with
};

/// What a ShellNew key says.
struct ShellNew {
    bool null_file = false, runs_program = false; // runs_program: "Command" or "Handler", the program makes the file itself
    std::wstring file; // "FileName"
    std::vector<std::uint8_t> data; // "Data"
};
/// The kind such a key stands for. Nothing for one that starts a program, and for one that says nothing.
std::optional<NewKind> kind_of(std::wstring_view extension, const ShellNew& says);
/// The kinds the programs on this PC registered, by label. Text files are not among them: they are always offered.
std::vector<NewKind> registered_kinds();

/// The name with the extension when it was typed without any: "report" is "report.docx", "report.txt" stays.
std::wstring with_extension(std::wstring_view name, std::wstring_view extension);
/// A label as part of a file name: without the characters no name can hold.
std::wstring for_a_name(std::wstring_view label);

} // namespace wincpp::files
