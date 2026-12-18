// Which Store apps and scheduled tasks purge removes. Pure rules with tests.
#pragma once
#include <span>
#include <string_view>

namespace wincpp::purge {

/// Removable junk by package name. System parts (the Store, Settings, the shell hosts, runtimes) never are.
bool is_junk(std::wstring_view package_name);

/// Telemetry scheduled tasks, as full task paths (Tiny11 deletes the same ones).
std::span<const std::wstring_view> telemetry_tasks() noexcept;

} // namespace wincpp::purge
