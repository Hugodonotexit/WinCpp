// Services and startup entries as Windows has them now, and switching them.
#pragma once
#include <vector>

#include "tables.h"

namespace wincpp::taskmgr {

std::vector<Service> services();
/// Starts or stops a service. The value is the Windows error code, 0 on success.
unsigned long control_service(const std::wstring& name, bool start) noexcept;

/// The Run keys and the Startup folders, for this user and for all users.
std::vector<StartupItem> startup_items();
/// Switches an entry the way Windows' own Task Manager does: the entry stays, its StartupApproved value changes.
/// The value is the Windows error code, 0 on success.
unsigned long set_startup_enabled(const StartupItem& item, bool enabled) noexcept;

} // namespace wincpp::taskmgr
