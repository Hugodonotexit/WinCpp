#include <catch2/catch_test_macros.hpp>

#include <wincpp/utf16.h>

#include "junk.h"

using namespace wincpp;

TEST_CASE("junk goes and the system stays", "[purge]") {
    for (const wchar_t* name : {L"Microsoft.BingNews", L"Clipchamp.Clipchamp", L"Microsoft.ZuneMusic", L"MicrosoftTeams", L"king.com.CandyCrushSaga",
                                L"Microsoft.Windows.DevHome", L"MicrosoftWindows.Client.WebExperience", L"5319275A.Facebook", L"MICROSOFT.BINGNEWS"}) {
        INFO(to_utf8(name));
        CHECK(purge::is_junk(name));
    }
    for (const wchar_t* name : {L"Microsoft.WindowsStore", L"windows.immersivecontrolpanel", L"Microsoft.Windows.ShellExperienceHost",
                                L"Microsoft.Windows.StartMenuExperienceHost", L"Microsoft.WindowsCalculator", L"Microsoft.XboxIdentityProvider",
                                L"MicrosoftWindows.Client.CBS", L"Microsoft.VCLibs.140.00", L"Microsoft.Windows.Photos", L"SomeVendor.SomeApp", L""}) {
        INFO(to_utf8(name));
        CHECK_FALSE(purge::is_junk(name));
    }
}

TEST_CASE("the telemetry tasks are full task paths", "[purge]") {
    CHECK(purge::telemetry_tasks().size() == 9);
    for (const std::wstring_view task : purge::telemetry_tasks()) {
        CHECK(task.starts_with(LR"(\Microsoft\Windows\)"));
        CHECK(task.back() != L'\\');
    }
}
