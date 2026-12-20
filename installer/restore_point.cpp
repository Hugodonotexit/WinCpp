// System restore points through srclient.dll (SRSetRestorePointW).
#include "install.h"

#include <algorithm>

#include <windows.h>
#include <objbase.h>
#include <sddl.h>
#include <srrestoreptapi.h>

#include <wil/resource.h>

#include <wincpp/files.h>

namespace wincpp::installer {

namespace {

using SetRestorePoint = BOOL(WINAPI*)(PRESTOREPOINTINFOW, PSTATEMGRSTATUS);

/// System Restore calls back into this process over COM as SYSTEM and the service accounts: they must be let in,
/// or the call fails with access denied. Done once, before the first call.
void allow_restore_callbacks() {
    static bool done = false;
    if (done) {
        return;
    }
    done = true;
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
        return;
    }
    // owner and group: administrators; COM execute rights (local + remote = 3) for network service, local service, SYSTEM, administrators
    wil::unique_hlocal_security_descriptor descriptor;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:BAG:BAD:(A;;0x3;;;NS)(A;;0x3;;;LS)(A;;0x3;;;SY)(A;;0x3;;;BA)", SDDL_REVISION_1, &descriptor, nullptr)) {
        // a failure shows as an error of the restore point call itself, which the caller reports
        (void)CoInitializeSecurity(descriptor.get(), -1, nullptr, nullptr, RPC_C_AUTHN_LEVEL_PKT_PRIVACY, RPC_C_IMP_LEVEL_IDENTIFY, nullptr, EOAC_NONE, nullptr);
    }
}

Result<long long> set_point(DWORD event, long long sequence, std::wstring_view description) {
    const wil::unique_hmodule library(LoadLibraryExW(L"srclient.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32));
    if (!library) {
        return io_error(L"srclient.dll", GetLastError());
    }
    const auto set = reinterpret_cast<SetRestorePoint>(reinterpret_cast<void*>(GetProcAddress(library.get(), "SRSetRestorePointW")));
    if (set == nullptr) {
        return io_error(L"SRSetRestorePointW", GetLastError());
    }
    allow_restore_callbacks();
    RESTOREPOINTINFOW info = {};
    info.dwEventType = event;
    info.dwRestorePtType = APPLICATION_INSTALL;
    info.llSequenceNumber = sequence;
    const std::size_t n = std::min<std::size_t>(description.size(), MAX_DESC_W - 1);
    std::copy_n(description.begin(), n, info.szDescription);
    STATEMGRSTATUS status = {};
    if (!set(&info, &status)) {
        return io_error(L"SRSetRestorePoint", status.nStatus);
    }
    return static_cast<long long>(status.llSequenceNumber);
}

} // namespace

Result<long long> begin_restore_point(std::wstring_view description) {
    return set_point(BEGIN_SYSTEM_CHANGE, 0, description);
}

void end_restore_point(long long sequence) {
    (void)set_point(END_SYSTEM_CHANGE, sequence, L"");
}

} // namespace wincpp::installer
