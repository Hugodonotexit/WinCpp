#include <catch2/catch_test_macros.hpp>

#include "openwithcore.h"

using namespace wincpp::openwith;

TEST_CASE("the picker's argument is a file or a link, with or without quotes", "[openwith]") {
    const std::wstring quoted = L"\"C:\\Some folder\\a b.xyz\"", plain = L"C:\\Some folder\\a b.xyz"; // apart: the macro cannot print raw texts with quotes
    CHECK(argument(quoted) == plain);
    CHECK(argument(LR"(  C:\a.xyz )") == LR"(C:\a.xyz)");
    CHECK(argument(L"").empty());
    CHECK(argument(L"\"").empty());
    CHECK(is_link(L"ms-gamebar:x"));
    CHECK(is_link(L"web+thing://a"));
    CHECK_FALSE(is_link(LR"(C:\a.xyz)"));
    CHECK_FALSE(is_link(LR"(\\server\share\a:b)"));
    CHECK_FALSE(is_link(L"a.xyz"));
}

TEST_CASE("only Game Bar's links end without a word", "[openwith]") {
    CHECK(dead_link(L"ms-gamebar:"));
    CHECK(dead_link(L"MS-GamingOverlay:///launch"));
    CHECK_FALSE(dead_link(L"ms-gamebarservices:x"));
    CHECK_FALSE(dead_link(L"https://ms-gamebar:x"));
    CHECK_FALSE(dead_link(LR"(C:\ms-gamebar)"));
}

TEST_CASE("the kind of a file is what stands after its last dot", "[openwith]") {
    CHECK(extension_of(LR"(C:\a.b\name.tar.xyz)") == L".xyz");
    CHECK(extension_of(LR"(C:\a.b\name)") == std::nullopt);
    CHECK(extension_of(LR"(C:\name.)") == std::nullopt);
    CHECK(extension_of(LR"(C:\read me. or not)") == std::nullopt);
    CHECK(extension_of(LR"(C:\.settings)") == L".settings"); // as Windows sees it
    CHECK(class_of(L".xyz") == L"WinCpp.open.xyz");
}

TEST_CASE("a kind of file can be given to an ordinary program, not to a Store app", "[openwith]") {
    CHECK(startable(LR"(C:\Tools\tool.EXE)"));
    CHECK_FALSE(startable(LR"(C:\Program Files\WindowsApps\Microsoft.WindowsNotepad_1\Notepad.exe)"));
    CHECK_FALSE(startable(L"tool.exe"));
    CHECK_FALSE(startable(LR"(C:\Tools\tool.bat)"));
    CHECK_FALSE(startable(L""));
    const std::wstring command = L"\"C:\\My tools\\tool.exe\" \"%1\"";
    CHECK(command_of(L"C:\\My tools\\tool.exe") == command);
}
