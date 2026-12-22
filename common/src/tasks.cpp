#include <wincpp/tasks.h>

#define SECURITY_WIN32
#include <windows.h>
#include <oleauto.h>
#include <security.h>
#include <taskschd.h>

#include <wil/com.h>
#include <wil/resource.h>

#include <wincpp/text.h>

#include "com_scope.h"

namespace wincpp::tasks {

namespace {

wil::unique_bstr bstr(std::wstring_view text) {
    return wil::unique_bstr(SysAllocStringLen(text.data(), static_cast<UINT>(text.size())));
}

wil::unique_variant variant(std::wstring_view text) {
    wil::unique_variant v;
    v.bstrVal = SysAllocStringLen(text.data(), static_cast<UINT>(text.size()));
    v.vt = static_cast<VARTYPE>(v.bstrVal != nullptr ? VT_BSTR : VT_EMPTY);
    return v;
}

Error failed(std::wstring_view path, HRESULT hr) {
    wchar_t code[16] = {};
    swprintf_s(code, L"0x%08X", static_cast<unsigned>(hr));
    return Error{tf<Text::task_failed>(path, std::wstring_view(code))};
}

bool not_found(HRESULT hr) noexcept {
    return hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
}

HRESULT connect(wil::com_ptr_nothrow<ITaskService>& service, wil::com_ptr_nothrow<ITaskFolder>& root) {
    HRESULT hr = CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&service));
    if (FAILED(hr)) {
        return hr;
    }
    const wil::unique_variant none;
    if (FAILED(hr = service->Connect(none, none, none, none))) {
        return hr;
    }
    const wil::unique_bstr root_path = bstr(L"\\");
    return service->GetFolder(root_path.get(), &root);
}

HRESULT find(std::wstring_view path, wil::com_ptr_nothrow<IRegisteredTask>& task) {
    wil::com_ptr_nothrow<ITaskService> service;
    wil::com_ptr_nothrow<ITaskFolder> root;
    const HRESULT hr = connect(service, root);
    if (FAILED(hr)) {
        return hr;
    }
    const wil::unique_bstr name = bstr(path);
    return root->GetTask(name.get(), &task);
}

void collect(ITaskFolder* folder, std::vector<std::wstring>& out, int depth) {
    wil::com_ptr_nothrow<IRegisteredTaskCollection> found;
    LONG count = 0;
    if (SUCCEEDED(folder->GetTasks(TASK_ENUM_HIDDEN, &found)) && SUCCEEDED(found->get_Count(&count))) {
        for (LONG i = 1; i <= count; ++i) {
            wil::unique_variant index;
            index.vt = VT_I4;
            index.lVal = i;
            wil::com_ptr_nothrow<IRegisteredTask> task;
            wil::unique_bstr path;
            if (SUCCEEDED(found->get_Item(index, &task)) && SUCCEEDED(task->get_Path(&path)) && path) {
                out.emplace_back(path.get());
            }
        }
    }
    wil::com_ptr_nothrow<ITaskFolderCollection> folders;
    if (depth < 16 && SUCCEEDED(folder->GetFolders(0, &folders)) && SUCCEEDED(folders->get_Count(&count))) {
        for (LONG i = 1; i <= count; ++i) {
            wil::unique_variant index;
            index.vt = VT_I4;
            index.lVal = i;
            wil::com_ptr_nothrow<ITaskFolder> sub;
            if (SUCCEEDED(folders->get_Item(index, &sub))) {
                collect(sub.get(), out, depth + 1);
            }
        }
    }
}

} // namespace

Result<std::vector<std::wstring>> list() {
    const ComScope com;
    wil::com_ptr_nothrow<ITaskService> service;
    wil::com_ptr_nothrow<ITaskFolder> root;
    if (const HRESULT hr = connect(service, root); FAILED(hr)) {
        return failed(L"\\", hr);
    }
    std::vector<std::wstring> out;
    collect(root.get(), out, 0);
    return out;
}

Result<std::optional<bool>> enabled(std::wstring_view path) {
    const ComScope com;
    wil::com_ptr_nothrow<IRegisteredTask> task;
    HRESULT hr = find(path, task);
    if (not_found(hr)) {
        return std::optional<bool>{};
    }
    VARIANT_BOOL on = VARIANT_FALSE;
    if (FAILED(hr) || FAILED(hr = task->get_Enabled(&on))) {
        return failed(path, hr);
    }
    return std::optional<bool>(on != VARIANT_FALSE);
}

Result<void> set_enabled(std::wstring_view path, bool on) {
    const ComScope com;
    wil::com_ptr_nothrow<IRegisteredTask> task;
    HRESULT hr = find(path, task);
    if (FAILED(hr) || FAILED(hr = task->put_Enabled(on ? VARIANT_TRUE : VARIANT_FALSE))) {
        return failed(path, hr);
    }
    return {};
}

Result<void> remove(std::wstring_view path) {
    const ComScope com;
    wil::com_ptr_nothrow<ITaskService> service;
    wil::com_ptr_nothrow<ITaskFolder> root;
    HRESULT hr = connect(service, root);
    if (SUCCEEDED(hr)) {
        const wil::unique_bstr name = bstr(path);
        hr = root->DeleteTask(name.get(), 0);
    }
    if (FAILED(hr) && !not_found(hr)) {
        return failed(path, hr);
    }
    return {};
}

void remove_folder_if_empty(std::wstring_view folder) {
    if (folder.empty() || folder == L"\\") {
        return;
    }
    const ComScope com;
    wil::com_ptr_nothrow<ITaskService> service;
    wil::com_ptr_nothrow<ITaskFolder> root;
    if (SUCCEEDED(connect(service, root))) {
        const wil::unique_bstr name = bstr(folder);
        (void)root->DeleteFolder(name.get(), 0); // the scheduler refuses while tasks or folders are inside
    }
}

Result<void> create_weekly(const Weekly& spec) {
    const std::size_t slash = spec.path.rfind(L'\\');
    if (slash == std::wstring::npos || slash + 1 >= spec.path.size()) {
        return failed(spec.path, E_INVALIDARG);
    }
    wchar_t user[512] = {};
    ULONG user_size = static_cast<ULONG>(std::size(user));
    if (!GetUserNameExW(NameSamCompatible, user, &user_size)) {
        return failed(spec.path, HRESULT_FROM_WIN32(GetLastError()));
    }
    wchar_t start[32] = {};
    swprintf_s(start, L"2025-01-05T%02d:00:00", spec.hour < 0 || spec.hour > 23 ? 12 : spec.hour); // a Sunday

    const ComScope com;
    wil::com_ptr_nothrow<ITaskService> service;
    wil::com_ptr_nothrow<ITaskFolder> root, folder;
    wil::com_ptr_nothrow<ITaskDefinition> definition;
    wil::com_ptr_nothrow<IPrincipal> principal;
    wil::com_ptr_nothrow<ITaskSettings> settings;
    wil::com_ptr_nothrow<ITriggerCollection> triggers;
    wil::com_ptr_nothrow<ITrigger> trigger;
    wil::com_ptr_nothrow<IWeeklyTrigger> weekly;
    wil::com_ptr_nothrow<IActionCollection> actions;
    wil::com_ptr_nothrow<IAction> action;
    wil::com_ptr_nothrow<IExecAction> exec;
    wil::com_ptr_nothrow<IRegisteredTask> registered;
    const wil::unique_bstr limit = bstr(L"PT2H"), start_b = bstr(start), exe = bstr(spec.exe), arguments = bstr(spec.arguments);
    const wil::unique_bstr parent = bstr(slash == 0 ? std::wstring_view(L"\\") : std::wstring_view(spec.path).substr(0, slash));
    const wil::unique_bstr name = bstr(std::wstring_view(spec.path).substr(slash + 1));
    const wil::unique_variant none, user_v = variant(user), sddl = variant(L"");

    HRESULT hr = connect(service, root);
    if (SUCCEEDED(hr) && slash != 0) {
        hr = root->CreateFolder(parent.get(), sddl, &folder);
        if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) {
            hr = service->GetFolder(parent.get(), &folder);
        }
    } else if (SUCCEEDED(hr)) {
        folder = root;
    }
    const bool ok = SUCCEEDED(hr) && SUCCEEDED(hr = service->NewTask(0, &definition)) &&
        SUCCEEDED(hr = definition->get_Principal(&principal)) && SUCCEEDED(hr = principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN)) &&
        SUCCEEDED(hr = principal->put_RunLevel(TASK_RUNLEVEL_HIGHEST)) &&
        SUCCEEDED(hr = definition->get_Settings(&settings)) && SUCCEEDED(hr = settings->put_StartWhenAvailable(VARIANT_TRUE)) &&
        SUCCEEDED(hr = settings->put_RunOnlyIfNetworkAvailable(VARIANT_TRUE)) && SUCCEEDED(hr = settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE)) &&
        SUCCEEDED(hr = settings->put_StopIfGoingOnBatteries(VARIANT_FALSE)) && SUCCEEDED(hr = settings->put_ExecutionTimeLimit(limit.get())) &&
        SUCCEEDED(hr = definition->get_Triggers(&triggers)) && SUCCEEDED(hr = triggers->Create(TASK_TRIGGER_WEEKLY, &trigger)) &&
        SUCCEEDED(hr = trigger->QueryInterface(IID_PPV_ARGS(&weekly))) && SUCCEEDED(hr = weekly->put_DaysOfWeek(1)) && // 1 = Sunday
        SUCCEEDED(hr = weekly->put_WeeksInterval(1)) && SUCCEEDED(hr = weekly->put_StartBoundary(start_b.get())) &&
        SUCCEEDED(hr = definition->get_Actions(&actions)) && SUCCEEDED(hr = actions->Create(TASK_ACTION_EXEC, &action)) &&
        SUCCEEDED(hr = action->QueryInterface(IID_PPV_ARGS(&exec))) && SUCCEEDED(hr = exec->put_Path(exe.get())) &&
        SUCCEEDED(hr = exec->put_Arguments(arguments.get())) &&
        SUCCEEDED(hr = folder->RegisterTaskDefinition(name.get(), definition.get(), TASK_CREATE_OR_UPDATE, user_v, none, TASK_LOGON_INTERACTIVE_TOKEN, sddl, &registered));
    if (!ok) {
        return failed(spec.path, hr);
    }
    return {};
}

Result<void> create_system_logon(const AtLogon& spec) {
    const std::size_t slash = spec.path.rfind(L'\\');
    if (slash == std::wstring::npos || slash + 1 >= spec.path.size()) {
        return failed(spec.path, E_INVALIDARG);
    }
    const ComScope com;
    wil::com_ptr_nothrow<ITaskService> service;
    wil::com_ptr_nothrow<ITaskFolder> root, folder;
    wil::com_ptr_nothrow<ITaskDefinition> definition;
    wil::com_ptr_nothrow<IPrincipal> principal;
    wil::com_ptr_nothrow<ITaskSettings> settings;
    wil::com_ptr_nothrow<ITriggerCollection> triggers;
    wil::com_ptr_nothrow<ITrigger> trigger;
    wil::com_ptr_nothrow<IActionCollection> actions;
    wil::com_ptr_nothrow<IAction> action;
    wil::com_ptr_nothrow<IExecAction> exec;
    wil::com_ptr_nothrow<IRegisteredTask> registered;
    const wil::unique_bstr no_limit = bstr(L"PT0S"), again_after = bstr(L"PT1M"), system_sid = bstr(L"S-1-5-18"), exe = bstr(spec.exe), arguments = bstr(spec.arguments);
    const wil::unique_bstr parent = bstr(slash == 0 ? std::wstring_view(L"\\") : std::wstring_view(spec.path).substr(0, slash));
    const wil::unique_bstr name = bstr(std::wstring_view(spec.path).substr(slash + 1));
    const wil::unique_variant none, system_v = variant(L"SYSTEM"), sddl = variant(L"");

    HRESULT hr = connect(service, root);
    if (SUCCEEDED(hr) && slash != 0) {
        hr = root->CreateFolder(parent.get(), sddl, &folder);
        if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) {
            hr = service->GetFolder(parent.get(), &folder);
        }
    } else if (SUCCEEDED(hr)) {
        folder = root;
    }
    const bool ok = SUCCEEDED(hr) && SUCCEEDED(hr = service->NewTask(0, &definition)) &&
        SUCCEEDED(hr = definition->get_Principal(&principal)) && SUCCEEDED(hr = principal->put_UserId(system_sid.get())) &&
        SUCCEEDED(hr = principal->put_LogonType(TASK_LOGON_SERVICE_ACCOUNT)) && SUCCEEDED(hr = principal->put_RunLevel(TASK_RUNLEVEL_HIGHEST)) &&
        SUCCEEDED(hr = definition->get_Settings(&settings)) && SUCCEEDED(hr = settings->put_ExecutionTimeLimit(no_limit.get())) &&
        SUCCEEDED(hr = settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE)) && SUCCEEDED(hr = settings->put_StopIfGoingOnBatteries(VARIANT_FALSE)) &&
        SUCCEEDED(hr = settings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW)) && SUCCEEDED(hr = settings->put_RestartCount(3)) &&
        SUCCEEDED(hr = settings->put_RestartInterval(again_after.get())) &&
        SUCCEEDED(hr = definition->get_Triggers(&triggers)) && SUCCEEDED(hr = triggers->Create(TASK_TRIGGER_LOGON, &trigger)) &&
        SUCCEEDED(hr = definition->get_Actions(&actions)) && SUCCEEDED(hr = actions->Create(TASK_ACTION_EXEC, &action)) &&
        SUCCEEDED(hr = action->QueryInterface(IID_PPV_ARGS(&exec))) && SUCCEEDED(hr = exec->put_Path(exe.get())) &&
        SUCCEEDED(hr = exec->put_Arguments(arguments.get())) &&
        SUCCEEDED(hr = folder->RegisterTaskDefinition(name.get(), definition.get(), TASK_CREATE_OR_UPDATE, system_v, none, TASK_LOGON_SERVICE_ACCOUNT, sddl, &registered));
    if (!ok) {
        return failed(spec.path, hr);
    }
    return {};
}

Result<void> create_user_logon(const AtLogon& spec) {
    const std::size_t slash = spec.path.rfind(L'\\');
    if (slash == std::wstring::npos || slash + 1 >= spec.path.size()) {
        return failed(spec.path, E_INVALIDARG);
    }
    wchar_t user[512] = {};
    ULONG user_size = static_cast<ULONG>(std::size(user));
    if (!GetUserNameExW(NameSamCompatible, user, &user_size)) {
        return failed(spec.path, HRESULT_FROM_WIN32(GetLastError()));
    }
    const ComScope com;
    wil::com_ptr_nothrow<ITaskService> service;
    wil::com_ptr_nothrow<ITaskFolder> root, folder;
    wil::com_ptr_nothrow<ITaskDefinition> definition;
    wil::com_ptr_nothrow<IPrincipal> principal;
    wil::com_ptr_nothrow<ITaskSettings> settings;
    wil::com_ptr_nothrow<ITriggerCollection> triggers;
    wil::com_ptr_nothrow<ITrigger> trigger;
    wil::com_ptr_nothrow<IActionCollection> actions;
    wil::com_ptr_nothrow<IAction> action;
    wil::com_ptr_nothrow<IExecAction> exec;
    wil::com_ptr_nothrow<IRegisteredTask> registered;
    const wil::unique_bstr no_limit = bstr(L"PT0S"), again_after = bstr(L"PT1M"), exe = bstr(spec.exe), arguments = bstr(spec.arguments), account = bstr(user);
    const wil::unique_bstr parent = bstr(slash == 0 ? std::wstring_view(L"\\") : std::wstring_view(spec.path).substr(0, slash));
    const wil::unique_bstr name = bstr(std::wstring_view(spec.path).substr(slash + 1));
    const wil::unique_variant none, user_v = variant(user), sddl = variant(L"");

    HRESULT hr = connect(service, root);
    if (SUCCEEDED(hr) && slash != 0) {
        hr = root->CreateFolder(parent.get(), sddl, &folder);
        if (hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS)) {
            hr = service->GetFolder(parent.get(), &folder);
        }
    } else if (SUCCEEDED(hr)) {
        folder = root;
    }
    const bool ok = SUCCEEDED(hr) && SUCCEEDED(hr = service->NewTask(0, &definition)) &&
        SUCCEEDED(hr = definition->get_Principal(&principal)) && SUCCEEDED(hr = principal->put_UserId(account.get())) &&
        SUCCEEDED(hr = principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN)) && SUCCEEDED(hr = principal->put_RunLevel(TASK_RUNLEVEL_LUA)) &&
        SUCCEEDED(hr = definition->get_Settings(&settings)) && SUCCEEDED(hr = settings->put_ExecutionTimeLimit(no_limit.get())) &&
        SUCCEEDED(hr = settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE)) && SUCCEEDED(hr = settings->put_StopIfGoingOnBatteries(VARIANT_FALSE)) &&
        SUCCEEDED(hr = settings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW)) && SUCCEEDED(hr = settings->put_RestartCount(3)) &&
        SUCCEEDED(hr = settings->put_RestartInterval(again_after.get())) &&
        SUCCEEDED(hr = definition->get_Triggers(&triggers)) && SUCCEEDED(hr = triggers->Create(TASK_TRIGGER_LOGON, &trigger)) &&
        SUCCEEDED(hr = definition->get_Actions(&actions)) && SUCCEEDED(hr = actions->Create(TASK_ACTION_EXEC, &action)) &&
        SUCCEEDED(hr = action->QueryInterface(IID_PPV_ARGS(&exec))) && SUCCEEDED(hr = exec->put_Path(exe.get())) &&
        SUCCEEDED(hr = exec->put_Arguments(arguments.get())) &&
        SUCCEEDED(hr = folder->RegisterTaskDefinition(name.get(), definition.get(), TASK_CREATE_OR_UPDATE, user_v, none, TASK_LOGON_INTERACTIVE_TOKEN, sddl, &registered));
    if (!ok) {
        return failed(spec.path, hr);
    }
    return {};
}

Result<void> run(std::wstring_view path) {
    const ComScope com;
    wil::com_ptr_nothrow<IRegisteredTask> task;
    wil::com_ptr_nothrow<IRunningTask> running;
    const wil::unique_variant none;
    HRESULT hr = find(path, task);
    if (FAILED(hr) || FAILED(hr = task->Run(none, &running))) {
        return failed(path, hr);
    }
    return {};
}

Result<void> stop(std::wstring_view path) {
    const ComScope com;
    wil::com_ptr_nothrow<IRegisteredTask> task;
    HRESULT hr = find(path, task);
    if (SUCCEEDED(hr)) {
        hr = task->Stop(0);
    }
    if (FAILED(hr) && !not_found(hr)) {
        return failed(path, hr);
    }
    return {};
}

} // namespace wincpp::tasks
