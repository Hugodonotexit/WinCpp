// Network traffic by process, from Windows' own event stream (the provider Microsoft-Windows-Kernel-Network).
// Only an administrator may listen to it: without those rights start() gives nothing and the column stays empty.
#pragma once
#include <cstdint>
#include <memory>
#include <unordered_map>

namespace wincpp::taskmgr {

class NetUse {
public:
    /// Nothing when this user may not listen, or Windows refuses.
    static std::unique_ptr<NetUse> start();
    ~NetUse();
    NetUse(const NetUse&) = delete;
    NetUse& operator=(const NetUse&) = delete;
    /// Bytes received plus sent by process id since the last call.
    std::unordered_map<std::uint32_t, std::uint64_t> take();

private:
    NetUse() = default;
    std::uint64_t session_ = 0;
};

} // namespace wincpp::taskmgr
