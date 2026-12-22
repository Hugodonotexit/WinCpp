// Folders WinCpp uses, whole-file reads and writes, console output.
#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include <wincpp/result.h>

namespace wincpp {

std::filesystem::path program_files();
std::filesystem::path roaming_app_data();
std::filesystem::path program_data();
std::filesystem::path exe_path();

/// %ProgramFiles%\WinCpp: the programs and the journals. Only administrators can write here.
std::filesystem::path install_root();
/// %APPDATA%\WinCpp\config.ini: the one settings file.
std::filesystem::path config_path();

/// The whole file; no value when it does not exist.
Result<std::optional<std::string>> read_file(const std::filesystem::path& path);
/// Writes a temporary file next to `path` and renames it over: a crash leaves the old file or the new one, never half.
Result<void> write_file_atomic(const std::filesystem::path& path, std::string_view bytes);

/// Overwrites the file where it lies, keeping its permissions: for files Windows owns (hosts).
Result<void> write_file_in_place(const std::filesystem::path& path, std::string_view bytes);

/// A Win32 error as "{what}: error {code}".
Error io_error(std::wstring_view what, unsigned long code);
/// What Windows says about an error code or an HRESULT, in one line without the full stop; empty when it knows none.
std::wstring system_text(unsigned long code);

/// To the console as UTF-16, or as UTF-8 when the output is a file or a pipe.
void write_out(std::wstring_view text);
void write_err(std::wstring_view text);

} // namespace wincpp
