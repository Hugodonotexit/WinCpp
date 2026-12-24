// wincpp-devices: devices grouped by class (absent ones too on request), problem codes, enable and disable,
// rescan, and Windows' own driver update, rollback and removal. Changes need administrator.
#include <algorithm>
#include <map>
#include <string>
#include <vector>

#include <wincpp/config.h>
#include <wincpp/processes.h>
#include <wincpp/text.h>
#include <wincpp/ui/ui.h>

#include <setupapi.h>
#include <cfgmgr32.h>
#include <newdev.h>

#include "devrules.h"

using namespace wincpp;
using namespace wincpp::ui;
namespace dev = wincpp::devices;

namespace {

constexpr UINT kTreeId = 1, kInfoId = 2;
enum Command : UINT { kEnable = 1001, kDisable, kRescan, kRefresh, kElevate, kUpdate, kRollback, kUninstall, kAbsent };
constexpr LPARAM kClassNode = -1;

struct Device {
    SP_DEVINFO_DATA data{};
    std::wstring name, device_class, maker, hardware_id;
    ULONG problem = 0;
    bool absent = false;
};

struct State {
    HWND main = nullptr, tree = nullptr, info = nullptr;
    HDEVINFO set = INVALID_HANDLE_VALUE; // the devices' data points into it, so it lives as long as the list
    std::vector<Device> devices;
    bool show_absent = false;
};
State g;

void free_set() {
    if (g.set != INVALID_HANDLE_VALUE) {
        SetupDiDestroyDeviceInfoList(g.set);
        g.set = INVALID_HANDLE_VALUE;
    }
}

/// A text property of the device; a multi-string gives its first line.
std::wstring property(SP_DEVINFO_DATA& data, DWORD what) {
    wchar_t buffer[512]{};
    if (!SetupDiGetDeviceRegistryPropertyW(g.set, &data, what, nullptr, reinterpret_cast<PBYTE>(buffer), sizeof(buffer) - sizeof(wchar_t), nullptr)) {
        return {};
    }
    return buffer;
}

void load() {
    free_set();
    g.devices.clear();
    SendMessageW(g.tree, TVM_DELETEITEM, 0, reinterpret_cast<LPARAM>(TVI_ROOT));
    set_text(g.info, L"");
    g.set = SetupDiGetClassDevsW(nullptr, nullptr, nullptr, DIGCF_ALLCLASSES | (g.show_absent ? 0u : DIGCF_PRESENT));
    if (g.set == INVALID_HANDLE_VALUE) {
        return;
    }
    std::map<std::wstring, std::vector<std::size_t>> groups; // class description -> devices
    for (DWORD i = 0;; ++i) {
        Device d;
        d.data.cbSize = sizeof(d.data);
        if (!SetupDiEnumDeviceInfo(g.set, i, &d.data)) {
            break;
        }
        d.name = property(d.data, SPDRP_FRIENDLYNAME);
        if (d.name.empty()) {
            d.name = property(d.data, SPDRP_DEVICEDESC);
        }
        d.device_class = property(d.data, SPDRP_CLASS);
        d.maker = property(d.data, SPDRP_MFG);
        d.hardware_id = property(d.data, SPDRP_HARDWAREID);
        ULONG status = 0;
        // no status at all = the device is not there now
        d.absent = CM_Get_DevNode_Status(&status, &d.problem, d.data.DevInst, 0) != CR_SUCCESS;
        if (d.absent || (status & DN_HAS_PROBLEM) == 0) {
            d.problem = 0;
        }
        wchar_t description[256]{};
        const bool known = SetupDiGetClassDescriptionW(&d.data.ClassGuid, description, static_cast<DWORD>(std::size(description)), nullptr) != FALSE;
        groups[known ? std::wstring(description) : std::wstring(t(Text::dev_other))].push_back(g.devices.size());
        g.devices.push_back(std::move(d));
    }
    SendMessageW(g.tree, WM_SETREDRAW, FALSE, 0);
    for (auto& [name, members] : groups) {
        std::sort(members.begin(), members.end(), [](std::size_t a, std::size_t b) { return lstrcmpiW(g.devices[a].name.c_str(), g.devices[b].name.c_str()) < 0; });
        const HTREEITEM top = add_node(g.tree, nullptr, name, kClassNode, true);
        bool broken = false;
        for (const std::size_t i : members) {
            const Device& d = g.devices[i];
            broken |= d.problem != 0;
            add_node(g.tree, top, dev::label(d.name, d.absent, d.problem, t(Text::dev_absent)), static_cast<LPARAM>(i), false);
        }
        if (broken) {
            expand_node(g.tree, top); // a problem is what one opens this window for
        }
    }
    SendMessageW(g.tree, WM_SETREDRAW, TRUE, 0);
}

Device* selected() {
    const auto param = node_param(g.tree, tree_next(g.tree, TVGN_CARET, nullptr));
    if (!param || *param < 0 || static_cast<std::size_t>(*param) >= g.devices.size()) {
        return nullptr;
    }
    return &g.devices[static_cast<std::size_t>(*param)];
}

std::wstring problem_text(ULONG code) {
    switch (code) {
    case 0: return std::wstring(t(Text::dev_ok));
    case CM_PROB_DISABLED: return std::wstring(t(Text::dev_disabled));
    case CM_PROB_FAILED_INSTALL: return std::wstring(t(Text::dev_no_driver));
    default: return tf<Text::dev_problem>(std::to_wstring(code));
    }
}

void describe() {
    const Device* d = selected();
    if (d == nullptr) {
        set_text(g.info, L"");
        return;
    }
    const std::wstring status = d->absent ? std::wstring(t(Text::dev_not_connected)) : problem_text(d->problem);
    set_text(g.info, d->name + L"\r\n\r\n" + std::wstring(t(Text::dev_status)) + L": " + status + L"\r\n" + std::wstring(t(Text::dev_maker)) + L": " + d->maker + L"\r\n" +
                         std::wstring(t(Text::dev_class)) + L": " + d->device_class + L"\r\nID: " + d->hardware_id);
}

/// Why a change did not happen: without administrator rights that is the reason worth showing.
void failed(const Device& d, DWORD code) {
    if (!is_elevated()) {
        if (confirm(g.main, t(Text::dev_need_admin))) {
            PostMessageW(g.main, WM_COMMAND, kElevate, 0); // posted: the caller is not through with its row yet
        }
    } else {
        os_error(g.main, d.name, code);
    }
}

void set_enabled(bool enable) {
    Device* d = selected();
    if (d == nullptr) {
        return;
    }
    if (!enable) {
        if (!dev::may_disable(d->device_class)) {
            info(g.main, t(Text::dev_cannot_disable));
            return;
        }
        if (!confirm(g.main, tf<Text::dev_disable_ask>(d->name))) {
            return;
        }
    }
    SP_PROPCHANGE_PARAMS params{};
    params.ClassInstallHeader.cbSize = sizeof(SP_CLASSINSTALL_HEADER);
    params.ClassInstallHeader.InstallFunction = DIF_PROPERTYCHANGE;
    params.StateChange = enable ? DICS_ENABLE : DICS_DISABLE;
    params.Scope = DICS_FLAG_GLOBAL;
    if (SetupDiSetClassInstallParamsW(g.set, &d->data, &params.ClassInstallHeader, sizeof(params)) && SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, g.set, &d->data)) {
        load();
    } else {
        failed(*d, GetLastError());
    }
}

enum class Driver { update, rollback, uninstall };

/// Windows' own driver calls (newdev.dll), so its wizard, checks and restore points apply.
void driver(Driver what) {
    Device* d = selected();
    if (d == nullptr) {
        return;
    }
    if (what == Driver::uninstall && !dev::may_uninstall(d->device_class, d->absent)) {
        info(g.main, t(Text::dev_cannot_remove));
        return;
    }
    if ((what == Driver::rollback && !confirm(g.main, tf<Text::dev_rollback_ask>(d->name))) || (what == Driver::uninstall && !confirm(g.main, tf<Text::dev_remove_ask>(d->name)))) {
        return;
    }
    BOOL reboot = FALSE;
    BOOL ok = FALSE;
    switch (what) {
    case Driver::update: ok = DiShowUpdateDevice(g.main, g.set, &d->data, 0, &reboot); break;
    case Driver::rollback: ok = DiRollbackDriver(g.set, &d->data, g.main, 0, &reboot); break;
    case Driver::uninstall: ok = DiUninstallDevice(g.main, g.set, &d->data, 0, &reboot); break;
    }
    if (!ok) {
        const DWORD code = GetLastError();
        if (code != ERROR_CANCELLED) { // the wizard reports "cancelled" when it is just closed
            failed(*d, code);
        }
        return;
    }
    if (reboot) {
        info(g.main, t(Text::dev_restart));
    }
    load();
}

void rescan() {
    DEVINST root = 0;
    if (CM_Locate_DevNodeW(&root, nullptr, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS) {
        CM_Reenumerate_DevNode(root, CM_REENUMERATE_SYNCHRONOUS);
    }
    load();
}

void create(HWND h) {
    g.main = h;
    g.tree = tree(h, kTreeId);
    g.info = ctl(h, L"EDIT", L"", ES_MULTILINE | ES_READONLY, WS_EX_CLIENTEDGE, kInfoId);
    const auto item = [](UINT id, Text name, const wchar_t* key = L"") { return MenuItem{id, std::wstring(t(name)) + key}; };
    const Menu menus[] = {{std::wstring(t(Text::dev_action)), {item(kEnable, Text::dev_enable), item(kDisable, Text::dev_disable), {0, L""}, item(kUpdate, Text::dev_update),
        item(kRollback, Text::dev_rollback), item(kUninstall, Text::dev_uninstall), {0, L""}, item(kAbsent, Text::dev_toggle_absent), item(kRescan, Text::dev_rescan),
        item(kRefresh, Text::dev_refresh, L"\tF5"), item(kElevate, Text::dev_elevate)}}};
    set_menu(h, menus);
    load();
}

void command(HWND h, UINT id) {
    switch (id) {
    case kEnable: set_enabled(true); break;
    case kDisable: set_enabled(false); break;
    case kRescan: rescan(); break;
    case kRefresh: load(); break;
    case kElevate:
        if (relaunch_elevated(L"")) {
            DestroyWindow(h);
        }
        break;
    case kUpdate: driver(Driver::update); break;
    case kRollback: driver(Driver::rollback); break;
    case kUninstall: driver(Driver::uninstall); break;
    case kAbsent:
        g.show_absent = !g.show_absent;
        load();
        break;
    default: break;
    }
}

LRESULT CALLBACK window_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        create(h);
        return 0;
    case WM_SIZE: {
        const SIZE c = client(h);
        const int width = static_cast<int>(c.cx), height = static_cast<int>(c.cy);
        const int left = width * 3 / 5;
        place(g.tree, 0, 0, left, height);
        place(g.info, left, 0, width - left, height);
        return 0;
    }
    case WM_SETFOCUS:
        SetFocus(g.tree);
        return 0;
    case WM_NOTIFY: {
        const auto* n = reinterpret_cast<const NMHDR*>(lp);
        if (n->idFrom == kTreeId && n->code == TVN_SELCHANGEDW) {
            describe();
        }
        return 0;
    }
    case WM_COMMAND:
        if (lp == 0) { // menu and keys only
            command(h, LOWORD(wp));
        }
        return 0;
    case WM_DESTROY:
        free_set();
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(h, msg, wp, lp);
    }
}

} // namespace

int WINAPI wWinMain(_In_ HINSTANCE, _In_opt_ HINSTANCE, _In_ PWSTR, _In_ int) {
    apply_configured_language();
    const HWND main = window(L"WinCppDevices", t(Text::dev_title), 860, 600, window_proc);
    const Key keys[] = {{false, VK_F5, kRefresh}};
    return run(main, keys);
}
