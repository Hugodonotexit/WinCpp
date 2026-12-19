#include "netuse.h"

#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include <windows.h>

#include <evntcons.h>
#include <evntrace.h>

#include <wincpp/processes.h>

#include "perf.h"

namespace wincpp::taskmgr {

namespace {

constexpr GUID kKernelNetwork = {0x7DD42A49, 0x5329, 0x4832, {0x8D, 0xFD, 0x43, 0xD9, 0x79, 0x15, 0x3A, 0x88}};
constexpr wchar_t kSession[] = L"WinCppTaskmgrNet";

std::mutex g_lock;
std::unordered_map<std::uint32_t, std::uint64_t> g_bytes;

/// EVENT_TRACE_PROPERTIES with the session's name right behind it, as Windows wants it. 8-byte units: aligned.
std::vector<std::uint64_t> properties() {
    const std::size_t head = sizeof(EVENT_TRACE_PROPERTIES), total = head + sizeof(kSession);
    std::vector<std::uint64_t> buffer((total + 7) / 8);
    auto* p = reinterpret_cast<EVENT_TRACE_PROPERTIES*>(buffer.data());
    p->Wnode.BufferSize = static_cast<ULONG>(buffer.size() * 8);
    p->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    p->Wnode.ClientContext = 1; // the clock: QueryPerformanceCounter
    p->LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
    p->LoggerNameOffset = static_cast<ULONG>(head);
    return buffer;
}

void WINAPI on_event(EVENT_RECORD* record) {
    if (record == nullptr || !IsEqualGUID(record->EventHeader.ProviderId, kKernelNetwork)) {
        return;
    }
    const auto use = net_event(record->EventHeader.EventDescriptor.Id,
        std::span<const std::uint8_t>(static_cast<const std::uint8_t*>(record->UserData), record->UserData != nullptr ? record->UserDataLength : 0));
    if (use) {
        const std::scoped_lock hold(g_lock);
        g_bytes[use->pid] += use->bytes;
    }
}

} // namespace

std::unique_ptr<NetUse> NetUse::start() {
    if (!is_elevated()) {
        return nullptr;
    }
    // a session a crashed copy left behind would refuse the name
    std::vector<std::uint64_t> stale = properties();
    ControlTraceW(0, kSession, reinterpret_cast<EVENT_TRACE_PROPERTIES*>(stale.data()), EVENT_TRACE_CONTROL_STOP);
    std::vector<std::uint64_t> made = properties();
    TRACEHANDLE session = 0;
    if (StartTraceW(&session, kSession, reinterpret_cast<EVENT_TRACE_PROPERTIES*>(made.data())) != ERROR_SUCCESS) {
        return nullptr;
    }
    if (EnableTraceEx2(session, &kKernelNetwork, EVENT_CONTROL_CODE_ENABLE_PROVIDER, TRACE_LEVEL_INFORMATION, ~0ULL, 0, 0, nullptr) != ERROR_SUCCESS) {
        ControlTraceW(session, nullptr, reinterpret_cast<EVENT_TRACE_PROPERTIES*>(made.data()), EVENT_TRACE_CONTROL_STOP);
        return nullptr;
    }
    std::thread([] {
        wchar_t name[sizeof(kSession) / sizeof(wchar_t)];
        std::memcpy(name, kSession, sizeof(kSession));
        EVENT_TRACE_LOGFILEW log = {};
        log.LoggerName = name;
        log.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
        log.EventRecordCallback = on_event;
        TRACEHANDLE trace = OpenTraceW(&log);
        if (trace != INVALID_PROCESSTRACE_HANDLE) {
            ProcessTrace(&trace, 1, nullptr, nullptr); // returns when the session is stopped
            CloseTrace(trace);
        }
    }).detach();
    std::unique_ptr<NetUse> out(new NetUse());
    out->session_ = session;
    return out;
}

NetUse::~NetUse() {
    std::vector<std::uint64_t> buffer = properties();
    ControlTraceW(session_, nullptr, reinterpret_cast<EVENT_TRACE_PROPERTIES*>(buffer.data()), EVENT_TRACE_CONTROL_STOP);
}

std::unordered_map<std::uint32_t, std::uint64_t> NetUse::take() {
    const std::scoped_lock hold(g_lock);
    return std::exchange(g_bytes, {});
}

} // namespace wincpp::taskmgr
