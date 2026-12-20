// COM for the length of one call, on whatever thread it happens to be made.
#pragma once
#include <objbase.h>

namespace wincpp {

struct ComScope {
    // a thread that already runs COM in the other mode (RPC_E_CHANGED_MODE) can still use it: nothing to undo then
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ComScope() = default;
    ~ComScope() {
        if (SUCCEEDED(hr)) {
            CoUninitialize();
        }
    }
    ComScope(const ComScope&) = delete;
    ComScope& operator=(const ComScope&) = delete;
};

} // namespace wincpp
