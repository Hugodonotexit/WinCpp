#include "bright.h"

#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#include <windows.h>
#include <ole2.h>
#include <oleauto.h>

#include <highlevelmonitorconfigurationapi.h>
#include <physicalmonitorenumerationapi.h>
#include <wbemidl.h>

#include <wil/com.h>
#include <wil/resource.h>

namespace wincpp::panel::bright {

namespace {

struct Screen {
    HANDLE monitor = nullptr;
    DWORD low = 0, high = 100;
};

struct {
    std::mutex lock;
    std::condition_variable wake;
    std::optional<int> wanted;
    bool end = false;
    std::thread worker;
} g;

BOOL CALLBACK each_monitor(HMONITOR monitor, HDC, LPRECT, LPARAM out) {
    DWORD count = 0;
    if (!GetNumberOfPhysicalMonitorsFromHMONITOR(monitor, &count) || count == 0) {
        return TRUE;
    }
    std::vector<PHYSICAL_MONITOR> found(count);
    if (GetPhysicalMonitorsFromHMONITOR(monitor, count, found.data())) {
        auto& all = *reinterpret_cast<std::vector<HANDLE>*>(out);
        for (const PHYSICAL_MONITOR& one : found) {
            all.push_back(one.hPhysicalMonitor);
        }
    }
    return TRUE;
}

/// A laptop's panel. Nothing where Windows has no such class (a desktop PC).
struct Laptop {
    wil::com_ptr_nothrow<IWbemServices> wmi;

    bool open() {
        const auto locator = wil::CoCreateInstanceNoThrow<IWbemLocator>(CLSID_WbemLocator);
        const wil::unique_bstr space = wil::make_bstr_nothrow(L"ROOT\\WMI");
        return locator && space && SUCCEEDED(locator->ConnectServer(space.get(), nullptr, nullptr, nullptr, 0, nullptr, nullptr, &wmi)) &&
               SUCCEEDED(CoSetProxyBlanket(wmi.get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE));
    }

    /// The first object of a class, with one of its properties.
    wil::com_ptr_nothrow<IWbemClassObject> first(const wchar_t* query) const {
        const wil::unique_bstr language = wil::make_bstr_nothrow(L"WQL"), text = wil::make_bstr_nothrow(query);
        wil::com_ptr_nothrow<IEnumWbemClassObject> list;
        wil::com_ptr_nothrow<IWbemClassObject> one;
        ULONG got = 0;
        if (!wmi || !language || !text || FAILED(wmi->ExecQuery(language.get(), text.get(), WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, &list)) ||
            list->Next(2000, 1, &one, &got) != S_OK || got != 1) {
            return {};
        }
        return one;
    }

    std::optional<int> read() const {
        const auto panel = first(L"SELECT CurrentBrightness FROM WmiMonitorBrightness WHERE Active = TRUE");
        wil::unique_variant value;
        if (!panel || FAILED(panel->Get(L"CurrentBrightness", 0, &value, nullptr, nullptr)) || FAILED(VariantChangeType(&value, &value, 0, VT_I4))) {
            return std::nullopt;
        }
        return std::clamp(static_cast<int>(value.lVal), 0, 100);
    }

    void write(int percent) const {
        const auto panel = first(L"SELECT __PATH FROM WmiMonitorBrightnessMethods WHERE Active = TRUE");
        const wil::unique_bstr kind = wil::make_bstr_nothrow(L"WmiMonitorBrightnessMethods"), method = wil::make_bstr_nothrow(L"WmiSetBrightness");
        wil::unique_variant path;
        wil::com_ptr_nothrow<IWbemClassObject> type, shape, input;
        if (!panel || !kind || !method || FAILED(panel->Get(L"__PATH", 0, &path, nullptr, nullptr)) || path.vt != VT_BSTR || FAILED(wmi->GetObject(kind.get(), 0, nullptr, &type, nullptr)) ||
            FAILED(type->GetMethod(method.get(), 0, &shape, nullptr)) || !shape || FAILED(shape->SpawnInstance(0, &input))) {
            return;
        }
        wil::unique_variant wait, level;
        wait.vt = VT_I4;
        wait.lVal = 0;
        level.vt = VT_UI1;
        level.bVal = static_cast<BYTE>(std::clamp(percent, 0, 100));
        if (SUCCEEDED(input->Put(L"Timeout", 0, &wait, 0)) && SUCCEEDED(input->Put(L"Brightness", 0, &level, 0))) {
            (void)wmi->ExecMethod(path.bstrVal, method.get(), 0, nullptr, input.get(), nullptr, nullptr);
        }
    }
};

void work(HWND window, UINT message) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    {
        std::vector<HANDLE> monitors;
        EnumDisplayMonitors(nullptr, nullptr, each_monitor, reinterpret_cast<LPARAM>(&monitors));
        std::vector<Screen> screens;
        std::optional<int> now;
        for (const HANDLE monitor : monitors) {
            DWORD low = 0, current = 0, high = 0;
            if (GetMonitorBrightness(monitor, &low, &current, &high) && high > low) {
                screens.push_back({monitor, low, high});
                if (!now) {
                    now = static_cast<int>((std::clamp(current, low, high) - low) * 100 / (high - low));
                }
            }
        }
        Laptop laptop;
        const bool panel = screens.empty() && laptop.open();
        if (panel) {
            now = laptop.read();
        }
        PostMessageW(window, message, static_cast<WPARAM>(now.value_or(0)), now ? 1 : 0);
        for (;;) {
            int percent = 0;
            {
                std::unique_lock guard(g.lock);
                g.wake.wait(guard, [] { return g.end || g.wanted.has_value(); });
                if (g.end) {
                    break;
                }
                percent = *g.wanted;
                g.wanted.reset();
            }
            for (const Screen& screen : screens) {
                SetMonitorBrightness(screen.monitor, screen.low + (screen.high - screen.low) * static_cast<DWORD>(std::clamp(percent, 0, 100)) / 100);
            }
            if (panel && now) {
                laptop.write(percent);
            }
        }
        for (const HANDLE monitor : monitors) {
            DestroyPhysicalMonitor(monitor);
        }
    }
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
}

} // namespace

void start(HWND window, UINT message) {
    if (!g.worker.joinable()) {
        g.worker = std::thread(work, window, message);
    }
}

void set(int percent) {
    {
        const std::lock_guard guard(g.lock);
        g.wanted = percent;
    }
    g.wake.notify_one();
}

void stop() {
    {
        const std::lock_guard guard(g.lock);
        g.end = true;
    }
    g.wake.notify_one();
    if (g.worker.joinable()) {
        g.worker.detach(); // a monitor that answers slowly must not keep the window from closing
    }
}

} // namespace wincpp::panel::bright
