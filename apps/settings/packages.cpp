#include "packages.h"

#include <windows.h>

#include <winrt/Windows.ApplicationModel.Core.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Management.Deployment.h>
#include <winrt/base.h>

#include <wil/com.h>

#include <wincpp/processes.h>

namespace wincpp::settings {

namespace {

using winrt::Windows::ApplicationModel::PackageSignatureKind;
using winrt::Windows::Management::Deployment::PackageManager;

constexpr unsigned long kNothingFound = 0x8A150014; // winget's APPINSTALLER_CLI_ERROR_NO_APPLICATIONS_FOUND

std::wstring describe(const winrt::hresult_error& e) {
    wchar_t code[16] = {};
    swprintf_s(code, L"0x%08X", static_cast<unsigned>(e.code().value));
    std::wstring text(e.message());
    while (!text.empty() && (text.back() == L'\n' || text.back() == L'\r' || text.back() == L' ')) {
        text.pop_back();
    }
    return text.empty() ? std::wstring(code) : text + L" (" + code + L")";
}

} // namespace

std::vector<StoreApp> store_apps() {
    const auto com = wil::CoInitializeEx_failfast(COINIT_MULTITHREADED);
    std::vector<StoreApp> out;
    try { // C++/WinRT reports with exceptions
        for (const auto& package : PackageManager().FindPackagesForUser(L"")) { // this user's
            try {
                if (package.IsFramework() || package.IsResourcePackage() || package.IsOptional() || package.SignatureKind() == PackageSignatureKind::System || store_app_stays(package.Id().Name()) || !package.EffectiveExternalPath().empty()) {
                    continue; // the last: a desktop program that has a package only for its name; its own uninstaller is in the list
                }
                const auto entries = package.GetAppListEntries();
                if (entries.Size() == 0) {
                    continue; // a codec or another part the user never sees
                }
                const auto version = package.Id().Version();
                StoreApp app = {std::wstring(package.DisplayName()), std::wstring(package.PublisherDisplayName()),
                    std::to_wstring(version.Major) + L"." + std::to_wstring(version.Minor) + L"." + std::to_wstring(version.Build) + L"." + std::to_wstring(version.Revision), std::wstring(package.Id().FullName()),
                    std::wstring(entries.GetAt(0).AppUserModelId())};
                if (app.name.empty()) {
                    app.name = entries.GetAt(0).DisplayInfo().DisplayName();
                }
                if (!app.name.empty()) {
                    out.push_back(std::move(app));
                }
            } catch (const winrt::hresult_error&) {
                continue; // a half-removed package that cannot even say its name
            }
        }
    } catch (const winrt::hresult_error&) {
        return out; // the package service is off: the desktop programs are listed all the same
    }
    return out;
}

Result<void> remove_store_app(const std::wstring& package) {
    const auto com = wil::CoInitializeEx_failfast(COINIT_MULTITHREADED);
    try {
        const auto result = PackageManager().RemovePackageAsync(package).get();
        if (FAILED(result.ExtendedErrorCode())) {
            return Error{std::wstring(result.ErrorText())};
        }
    } catch (const winrt::hresult_error& e) {
        return Error{describe(e)};
    }
    return {};
}

std::filesystem::path winget() {
    wchar_t local[MAX_PATH] = {};
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        return {};
    }
    std::filesystem::path file = std::filesystem::path(local) / L"Microsoft" / L"WindowsApps" / L"winget.exe"; // a link of the App Installer package
    return GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES ? file : std::filesystem::path();
}

Result<std::vector<Package>> search_packages(const std::wstring& arguments) {
    const auto run = run_captured(winget(), arguments);
    if (!run) {
        return run.error();
    }
    if (run.value().code != 0 && run.value().code != kNothingFound) {
        wchar_t code[16] = {};
        swprintf_s(code, L"0x%08lX", run.value().code);
        return Error{code};
    }
    return found_packages(run.value().output);
}

Result<unsigned long> install_package(const std::wstring& arguments) {
    return run_and_wait(winget(), arguments);
}

} // namespace wincpp::settings
