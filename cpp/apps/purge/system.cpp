#include "system.h"

#include <algorithm>

#include <windows.h>
#include <oleauto.h>
#include <taskschd.h>

#include <winrt/base.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Management.Deployment.h>

#include <wil/com.h>
#include <wil/resource.h>

#include <wincpp/files.h>
#include <wincpp/text.h>

#include "junk.h"

namespace wincpp::purge {

namespace {

using winrt::Windows::ApplicationModel::Package;
using winrt::Windows::ApplicationModel::PackageSignatureKind;
using winrt::Windows::Management::Deployment::PackageManager;
using winrt::Windows::Management::Deployment::RemovalOptions;

std::wstring describe(const winrt::hresult_error& e) {
    wchar_t code[16] = {};
    swprintf_s(code, L"0x%08X", static_cast<unsigned>(e.code().value));
    std::wstring text(e.message());
    while (!text.empty() && (text.back() == L'\n' || text.back() == L'\r' || text.back() == L' ')) {
        text.pop_back();
    }
    return text.empty() ? std::wstring(code) : text + L" (" + code + L")";
}

void add_if_junk(std::vector<App>& out, const Package& package, bool provisioned) {
    try {
        const auto id = package.Id();
        const std::wstring name(id.Name());
        if (!is_junk(name)) {
            return;
        }
        // parts of Windows itself and shared runtimes are not for removal, whatever their name
        if (!provisioned && (package.IsFramework() || package.SignatureKind() == PackageSignatureKind::System)) {
            return;
        }
        out.push_back(App{std::wstring(id.FullName()), std::wstring(id.FamilyName()), name, provisioned});
    } catch (const winrt::hresult_error&) {
        // a half-removed package that cannot even say its name: leave it alone
    }
}

/// The task folder of a full task path and the task's own name.
wil::com_ptr_nothrow<ITaskFolder> folder_of(std::wstring_view path, wil::unique_bstr& leaf) {
    const std::size_t slash = path.rfind(L'\\');
    if (slash == std::wstring_view::npos) {
        return nullptr;
    }
    wil::com_ptr_nothrow<ITaskService> service;
    if (FAILED(CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&service)))) {
        return nullptr;
    }
    const wil::unique_variant none;
    if (FAILED(service->Connect(none, none, none, none))) {
        return nullptr;
    }
    const std::wstring parent(slash == 0 ? L"\\" : path.substr(0, slash));
    const wil::unique_bstr parent_b(SysAllocString(parent.c_str()));
    leaf.reset(SysAllocString(std::wstring(path.substr(slash + 1)).c_str()));
    wil::com_ptr_nothrow<ITaskFolder> folder;
    if (!parent_b || !leaf || FAILED(service->GetFolder(parent_b.get(), &folder))) {
        return nullptr;
    }
    return folder;
}

} // namespace

void init() {
    winrt::init_apartment();
}

Result<Found> find_apps() try {
    const PackageManager manager;
    Found found;
    try {
        for (const Package& package : manager.FindPackages()) { // of every user: administrators only
            add_if_junk(found.apps, package, false);
        }
        for (const Package& package : manager.FindProvisionedPackages()) {
            add_if_junk(found.apps, package, true);
        }
        found.all_users = true;
    } catch (const winrt::hresult_access_denied&) {
        found.apps.clear();
        for (const Package& package : manager.FindPackagesForUser(L"")) {
            add_if_junk(found.apps, package, false);
        }
    }
    std::stable_sort(found.apps.begin(), found.apps.end(), [](const App& a, const App& b) {
        return a.provisioned != b.provisioned ? !a.provisioned : a.name < b.name;
    });
    return found;
} catch (const winrt::hresult_error& e) {
    return Error{tf<Text::purge_list_failed>(describe(e))};
}

Result<void> remove_app(const App& app) try {
    const PackageManager manager;
    const auto result = app.provisioned ? manager.DeprovisionPackageForAllUsersAsync(app.family_name).get()
                                        : manager.RemovePackageAsync(app.full_name, RemovalOptions::RemoveForAllUsers).get();
    if (FAILED(result.ExtendedErrorCode())) {
        return Error{std::wstring(result.ErrorText())};
    }
    return {};
} catch (const winrt::hresult_error& e) {
    return Error{describe(e)};
}

bool task_exists(std::wstring_view path) {
    wil::unique_bstr leaf;
    const auto folder = folder_of(path, leaf);
    wil::com_ptr_nothrow<IRegisteredTask> task;
    return folder && SUCCEEDED(folder->GetTask(leaf.get(), &task));
}

Result<void> delete_task(std::wstring_view path) {
    wil::unique_bstr leaf;
    const auto folder = folder_of(path, leaf);
    if (!folder) {
        return io_error(path, ERROR_PATH_NOT_FOUND);
    }
    const HRESULT hr = folder->DeleteTask(leaf.get(), 0);
    if (FAILED(hr)) {
        return io_error(path, static_cast<unsigned long>(hr));
    }
    return {};
}

std::optional<std::filesystem::path> onedrive_setup() {
    wchar_t windows[MAX_PATH] = {};
    if (GetWindowsDirectoryW(windows, MAX_PATH) == 0) {
        return std::nullopt;
    }
    for (const wchar_t* dir : {L"SysWOW64", L"System32"}) {
        std::filesystem::path setup = std::filesystem::path(windows) / dir / L"OneDriveSetup.exe";
        std::error_code ec;
        if (std::filesystem::is_regular_file(setup, ec)) {
            return setup;
        }
    }
    return std::nullopt;
}

std::optional<std::filesystem::path> edge_setup() {
    wchar_t program_files_x86[MAX_PATH] = {};
    if (GetEnvironmentVariableW(L"ProgramFiles(x86)", program_files_x86, MAX_PATH) == 0) {
        return std::nullopt;
    }
    std::vector<std::filesystem::path> found;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(std::filesystem::path(program_files_x86) / L"Microsoft" / L"Edge" / L"Application", ec), end; !ec && it != end; it.increment(ec)) {
        std::filesystem::path setup = it->path() / L"Installer" / L"setup.exe";
        std::error_code ignored;
        if (std::filesystem::is_regular_file(setup, ignored)) {
            found.push_back(std::move(setup));
        }
    }
    if (found.empty()) {
        return std::nullopt;
    }
    return *std::max_element(found.begin(), found.end());
}

} // namespace wincpp::purge
