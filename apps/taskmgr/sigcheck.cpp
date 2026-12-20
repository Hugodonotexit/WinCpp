#include "sigcheck.h"

#include <windows.h>

#include <softpub.h>
#include <wintrust.h>

namespace wincpp::taskmgr {

bool file_missing(const std::wstring& path) {
    if (path.empty() || GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    const DWORD error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

Signature verify_signature(const std::wstring& path) {
    WINTRUST_FILE_INFO file = {sizeof(file)};
    file.pcwszFilePath = path.c_str();
    WINTRUST_DATA data = {sizeof(data)};
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &file;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL | WTD_REVOCATION_CHECK_NONE; // nothing is fetched from the network
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const auto no_window = static_cast<HWND>(INVALID_HANDLE_VALUE);
    const LONG result = WinVerifyTrust(no_window, &action, &data);
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(no_window, &action, &data);
    switch (static_cast<DWORD>(result)) {
    case ERROR_SUCCESS: return Signature::good;
    case static_cast<DWORD>(TRUST_E_NOSIGNATURE): return Signature::none;
    case static_cast<DWORD>(TRUST_E_SUBJECT_FORM_UNKNOWN):
    case static_cast<DWORD>(TRUST_E_PROVIDER_UNKNOWN): return Signature::unknown; // a kind of file that carries no signature
    default: return Signature::bad;
    }
}

SignatureCache::SignatureCache() : worker_([this](const std::stop_token& stop) { work(stop); }) {}

SignatureCache::~SignatureCache() {
    worker_.request_stop();
    wake_.notify_all();
}

Signature SignatureCache::get(const std::wstring& path) {
    const std::scoped_lock hold(lock_);
    if (const auto found = known_.find(path); found != known_.end()) {
        return found->second;
    }
    known_.emplace(path, Signature::unknown);
    queue_.push_back(path);
    wake_.notify_one();
    return Signature::unknown;
}

void SignatureCache::work(const std::stop_token& stop) {
    for (;;) {
        std::wstring path;
        {
            std::unique_lock hold(lock_);
            if (!wake_.wait(hold, stop, [this] { return !queue_.empty(); })) {
                return; // asked to stop
            }
            path = std::move(queue_.front());
            queue_.pop_front();
        }
        const Signature found = verify_signature(path);
        const std::scoped_lock hold(lock_);
        known_[path] = found;
    }
}

} // namespace wincpp::taskmgr
