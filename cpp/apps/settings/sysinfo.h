// What the settings pages ask of Windows and change in it.
#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "setapps.h"

namespace wincpp::settings {

/// A number under HKEY_CURRENT_USER; nothing when it is not there.
std::optional<std::uint32_t> user_number(const wchar_t* key, const wchar_t* name);
/// Writes it and tells running programs that a setting changed. The value is the Windows error code, 0 on success.
unsigned long set_user_number(const wchar_t* key, const wchar_t* name, std::uint32_t value);

/// The entries of the three Uninstall keys (all users 64- and 32-bit, this user).
std::vector<RawApp> read_uninstall_keys();
/// Starts a program's own uninstaller. No shell: the command is split into the program and its arguments.
/// The value is the Windows error code, 0 on success.
unsigned long start_uninstaller(const std::wstring& command);

/// The About page: names and their values, in the order to show; the names are for the window to translate.
enum class Fact { device, edition, version, build, processor, memory, system_type };
std::vector<std::pair<Fact, std::wstring>> about_facts(wchar_t point);

} // namespace wincpp::settings
