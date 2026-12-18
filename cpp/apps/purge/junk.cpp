#include "junk.h"

#include <string>

namespace wincpp::purge {

namespace {

/// Apps to remove: a package name starts with one of these (a name of 5+ letters without a dot also matches anywhere).
constexpr std::wstring_view kJunk[] = {
    L"Clipchamp.Clipchamp", L"Microsoft.BingNews", L"Microsoft.BingWeather", L"Microsoft.BingSearch", L"Microsoft.Copilot",
    L"Microsoft.Windows.Ai.Copilot.Provider", L"Microsoft.549981C3F5F10", // Cortana
    L"Microsoft.GamingApp", L"Microsoft.XboxGameOverlay", L"Microsoft.XboxGamingOverlay", L"Microsoft.XboxSpeechToTextOverlay", L"Microsoft.Xbox.TCUI",
    L"Microsoft.GetHelp", L"Microsoft.Getstarted", L"Microsoft.MicrosoftOfficeHub", L"Microsoft.Office.OneNote", L"Microsoft.MicrosoftSolitaireCollection",
    L"Microsoft.People", L"Microsoft.PowerAutomateDesktop", L"Microsoft.Todos", L"Microsoft.WindowsAlarms", L"microsoft.windowscommunicationsapps",
    L"Microsoft.WindowsFeedbackHub", L"Microsoft.WindowsMaps", L"Microsoft.WindowsSoundRecorder", L"Microsoft.YourPhone", L"Microsoft.ZuneMusic",
    L"Microsoft.ZuneVideo", L"MicrosoftCorporationII.MicrosoftFamily", L"MicrosoftCorporationII.QuickAssist", L"MicrosoftTeams", L"MSTeams",
    L"Microsoft.OutlookForWindows", L"Microsoft.Windows.DevHome", L"MicrosoftWindows.Client.WebExperience", // Widgets
    L"Microsoft.SkypeApp", L"Microsoft.MixedReality.Portal", L"Microsoft.Microsoft3DViewer", L"Microsoft.Print3D", L"Microsoft.Wallet",
    L"SpotifyAB.SpotifyMusic", L"Disney.", L"Netflix", L"TikTok", L"Facebook", L"Instagram", L"LinkedIn", L"Twitter", L"AmazonVideo", L"king.com.", L"Duolingo",
};

/// Never removed, whatever kJunk says: removing these breaks Settings, Start, the Store, sign-in or other apps.
constexpr std::wstring_view kProtected[] = {
    L"Microsoft.WindowsStore", L"Microsoft.StorePurchaseApp", L"Microsoft.DesktopAppInstaller", L"windows.immersivecontrolpanel",
    L"Microsoft.Windows.ShellExperienceHost", L"Microsoft.Windows.StartMenuExperienceHost", L"MicrosoftWindows.Client.", L"Microsoft.Windows.",
    L"Microsoft.NET", L"Microsoft.VCLibs", L"Microsoft.UI.Xaml", L"Microsoft.WindowsAppRuntime", L"Microsoft.SecHealthUI", L"Microsoft.AAD.BrokerPlugin",
    L"Microsoft.AccountsControl", L"Microsoft.LockApp", L"Microsoft.XboxIdentityProvider", L"Microsoft.GamingServices", L"Microsoft.WindowsTerminal",
    L"Microsoft.WindowsCalculator", L"Microsoft.Paint", L"Microsoft.ScreenSketch", L"Microsoft.Windows.Photos", L"Microsoft.WindowsNotepad",
};

/// Inside the protected "Microsoft.Windows." and "MicrosoftWindows.Client." families, these few are junk by their full name.
constexpr std::wstring_view kJunkAnyway[] = {
    L"Microsoft.Windows.Ai.Copilot.Provider", L"Microsoft.Windows.DevHome", L"MicrosoftWindows.Client.WebExperience",
};

constexpr std::wstring_view kTasks[] = {
    LR"(\Microsoft\Windows\Application Experience\Microsoft Compatibility Appraiser)",
    LR"(\Microsoft\Windows\Application Experience\ProgramDataUpdater)",
    LR"(\Microsoft\Windows\Application Experience\StartupAppTask)",
    LR"(\Microsoft\Windows\Customer Experience Improvement Program\Consolidator)",
    LR"(\Microsoft\Windows\Customer Experience Improvement Program\UsbCeip)",
    LR"(\Microsoft\Windows\Customer Experience Improvement Program\KernelCeipTask)",
    LR"(\Microsoft\Windows\Feedback\Siuf\DmClient)",
    LR"(\Microsoft\Windows\Feedback\Siuf\DmClientOnScenarioDownload)",
    LR"(\Microsoft\Windows\Windows Error Reporting\QueueReporting)",
};

/// Package names are ASCII: lower case without a Windows call keeps this file pure.
std::wstring lower(std::wstring_view text) {
    std::wstring out(text);
    for (wchar_t& c : out) {
        if (c >= L'A' && c <= L'Z') {
            c = static_cast<wchar_t>(c - L'A' + L'a');
        }
    }
    return out;
}

bool starts_with_any(const std::wstring& name, std::span<const std::wstring_view> list) {
    for (const std::wstring_view prefix : list) {
        if (name.starts_with(lower(prefix))) {
            return true;
        }
    }
    return false;
}

} // namespace

bool is_junk(std::wstring_view package_name) {
    const std::wstring name = lower(package_name);
    if (starts_with_any(name, kProtected) && !starts_with_any(name, kJunkAnyway)) {
        return false;
    }
    for (const std::wstring_view pattern : kJunk) {
        const std::wstring p = lower(pattern);
        if (name.starts_with(p) || (p.size() >= 5 && p.find(L'.') == std::wstring::npos && name.find(p) != std::wstring::npos)) {
            return true;
        }
    }
    return false;
}

std::span<const std::wstring_view> telemetry_tasks() noexcept {
    return kTasks;
}

} // namespace wincpp::purge
