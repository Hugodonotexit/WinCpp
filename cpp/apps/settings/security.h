// What Windows says about its protection (Security Center, registry, TPM), Defender's threat history from the
// event log, and Defender's own command line tool for scans and definition updates. Turning protection off is
// not here: Tamper Protection refuses any program but Windows' own window.
#pragma once
#include <optional>
#include <string>
#include <vector>

#include "setsecurity.h"

namespace wincpp::settings {

struct Protection {
    Health antivirus = Health::unknown, firewall = Health::unknown; // third-party products count too
    bool realtime = true, smartscreen = true, memory_integrity = false, secure_boot = false;
    std::wstring definitions;       // empty: unknown
    std::optional<std::wstring> tpm; // "2.0", "1.2"; nothing: none
};
Protection protection();

/// Reads the event log; may take a moment, so not on the window's thread.
std::vector<Threat> read_threats();

enum class DefenderJob { quick_scan, full_scan, update_definitions };
/// Runs Defender's MpCmdRun hidden and waits for it (a full scan can take hours). True: it ended with success,
/// which for a scan means that nothing was found.
bool run_defender(DefenderJob job);

/// Windows' own protection window.
void open_windows_security();

} // namespace wincpp::settings
