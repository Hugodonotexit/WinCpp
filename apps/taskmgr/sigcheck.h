// What "Worth a look" needs from Windows: whether a program's file is still there, and whether its digital
// signature holds. Checking a signature reads the whole file, so it is done on a thread of its own.
#pragma once
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

#include "suspect.h"

namespace wincpp::taskmgr {

/// Only "not found" counts: access denied, a file in use and other failures are no reason to call it deleted.
bool file_missing(const std::wstring& path);
/// WinVerifyTrust, without asking the network.
Signature verify_signature(const std::wstring& path);

class SignatureCache {
public:
    SignatureCache();
    ~SignatureCache();
    SignatureCache(const SignatureCache&) = delete;
    SignatureCache& operator=(const SignatureCache&) = delete;
    /// What is known at once; a file seen for the first time is queued and is `unknown` until its turn came.
    Signature get(const std::wstring& path);

private:
    void work(const std::stop_token& stop);
    std::mutex lock_;
    std::condition_variable_any wake_;
    std::unordered_map<std::wstring, Signature> known_;
    std::deque<std::wstring> queue_;
    std::jthread worker_;
};

} // namespace wincpp::taskmgr
