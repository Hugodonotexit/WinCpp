// Battery, power plans, the screen-off and sleep times, drives, the Recycle Bin and temporary files.
#pragma once
#include <cstdint>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

#include "setmodel.h"

namespace wincpp::settings {

BatteryInfo battery();

/// The power plans' names and which one is active.
struct Plans {
    std::vector<std::wstring> names;
    std::optional<std::size_t> active;
};
Plans power_plans();
/// Makes plan `index` of power_plans() the active one. The value is the Windows error code, 0 on success.
unsigned long set_power_plan(std::size_t index);

enum class Timeout { screen, sleep };
/// Seconds on mains power in the active plan; 0 is never. Nothing when it cannot be read.
std::optional<std::uint32_t> timeout(Timeout which);
/// For mains and battery alike. The value is the Windows error code, 0 on success.
unsigned long set_timeout(Timeout which, std::uint32_t seconds);

struct Drive {
    wchar_t letter = L'C';
    std::uint64_t free_bytes = 0, total = 0;
};
/// The fixed drives.
std::vector<Drive> drives();

/// How much the Recycle Bins of all drives hold; nothing when Windows does not say.
std::optional<std::uint64_t> recycle_bin_bytes();
/// Windows asks before it empties. The value is the Windows error code, 0 on success.
unsigned long empty_recycle_bin(void* owner_window);

struct TempUse {
    std::uint64_t bytes = 0, files = 0;
};
/// What cleaning the user's temporary folder would free: files last written more than a day ago. Both walks end
/// early when `stop` is asked for (the program closes); the value is then what was seen so far.
TempUse measure_temp(std::stop_token stop);
/// Deletes those files and the folders left empty. Never leaves the temporary folder: links and junctions in it
/// are not followed. Files in use stay. The value is what was freed.
TempUse clean_temp(std::stop_token stop);

} // namespace wincpp::settings
