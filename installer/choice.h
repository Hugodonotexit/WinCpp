// What the window of WinCpp.exe offers: the components in groups, the recommended ones, the ticks, and what the
// ticks mean once Apply is pressed. No Windows call: the tests run it.
#pragma once
#include <span>
#include <vector>

#include "install.h"

namespace wincpp::installer {

enum class Group { shell, replacements, programs, cleanup };
inline constexpr Group kGroups[] = {Group::shell, Group::replacements, Group::programs, Group::cleanup};
Group group_of(const Component& c) noexcept;
Text group_name(Group group) noexcept;
/// The components a first install ticks: they replace and remove nothing in Windows.
bool recommended(const Component& c) noexcept;

/// One component as the window shows it. `stale`: installed, and the installer carries another file than the one in place.
struct Mark {
    bool installed = false;
    bool stale = false;
    bool ticked = false;
};
/// Ticks or unticks the component at `index` of components(), and with it what cannot stand without it:
/// the shell needs the taskbar and the desktop.
void tick(std::span<Mark> marks, std::size_t index, bool on);

struct Choice {
    std::vector<const Component*> remove; // last installed first
    std::vector<const Component*> install; // in the order of components()
};
/// A tick on a component that is not installed, or installed from another file, installs it; an installed one
/// without its tick is removed; everything else stays as it is. `marks` is in the order of components().
Choice choose(std::span<const Mark> marks);

} // namespace wincpp::installer
