// Service start modes without sc.exe.
#pragma once
#include <cstdint>
#include <optional>
#include <string_view>

#include <wincpp/result.h>

namespace wincpp {

enum class StartMode { automatic, delayed_auto, demand, disabled };

/// "auto", "delayed-auto", "demand", "disabled": the names sc.exe uses, and the journal.
std::string_view to_string(StartMode mode) noexcept;
std::optional<StartMode> start_mode_from_string(std::string_view text) noexcept;
/// From a service's start type and delayed flag. No value for boot and system drivers: those are never touched.
std::optional<StartMode> start_mode_from(std::uint32_t start_type, bool delayed) noexcept;

/// No value when there is no such service.
Result<std::optional<StartMode>> service_start_mode(std::wstring_view name);
Result<void> set_service_start_mode(std::wstring_view name, StartMode mode);
bool service_exists(std::wstring_view name);
/// Asks a running service to stop and does not wait for it. A service that cannot be stopped keeps running until the reboot.
void stop_service(std::wstring_view name);
/// Asks a stopped service to start and does not wait for it.
void start_service(std::wstring_view name);

} // namespace wincpp
