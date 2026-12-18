// The device manager's rules that need no device: which classes Windows itself depends on, and how a device is
// labelled in the tree.
#pragma once
#include <string>
#include <string_view>

namespace wincpp::devices {

/// Disabling or removing a device of one of these classes can leave no screen, disk or input to undo it with.
bool is_protected(std::wstring_view device_class) noexcept;

/// May the device be disabled here? A protected class never.
inline bool may_disable(std::wstring_view device_class) noexcept { return !is_protected(device_class); }
/// May it be removed? A protected one only when it is not connected (a leftover entry).
inline bool may_uninstall(std::wstring_view device_class, bool absent) noexcept { return absent || !is_protected(device_class); }

/// The tree label: the name, marked when the device has a problem or is not connected.
std::wstring label(std::wstring_view name, bool absent, unsigned long problem, std::wstring_view absent_text);

} // namespace wincpp::devices
