// The settings that hold for the whole PC and need administrator rights: read here by anyone, written by a second
// process of this program that Windows asks about (`--machine <job>`, see settweaks.h).
#pragma once
#include <optional>
#include <string>

#include "settweaks.h"

namespace wincpp::settings {

/// Starts this program again with administrator rights and those arguments (Windows asks) and waits. The value is its
/// exit code, or an error code; ERROR_CANCELLED when the user said no. Not on the window's thread.
unsigned long run_self_elevated(const std::wstring& arguments);

/// Does the job: here when this process has the rights, else through run_self_elevated().
unsigned long run_machine_job(const MachineJob& job);
/// The job itself, in the process that has the rights. The value is the exit code.
int machine_job(const MachineJob& job);

/// A switch as it is now; nothing where this PC does not have it.
std::optional<bool> fast_startup();
std::optional<bool> graphics_queue(); // hardware-accelerated GPU scheduling, as the graphics driver reports it
std::optional<bool> newest_updates();
/// Until when updates are paused, as a date in the user's format; empty when they are not.
std::wstring updates_paused();
/// start * 100 + end, in hours.
int active_hours();

/// The adapter that leads to the internet: its id, its name and its IPv4 name servers (none: the network's).
struct MainAdapter {
    std::wstring id, name, servers;
};
std::optional<MainAdapter> main_adapter();
/// The network this PC is in.
struct NetworkPlace {
    std::wstring id, name;
    bool is_private = false, domain = false;
};
std::optional<NetworkPlace> network_place();

} // namespace wincpp::settings
