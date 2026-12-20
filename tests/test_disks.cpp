#include <catch2/catch_test_macros.hpp>

#include "diskrules.h"

using namespace wincpp::disks;

TEST_CASE("only a lettered volume that is neither the system's nor this program's may be destroyed", "[disks]") {
    CHECK(destructible(L"D:\\", L"C:", L"C:\\a\\w.exe") == L'D');
    CHECK(destructible(L"d:\\", L"C:", L"C:\\a\\w.exe") == L'D');
    CHECK_FALSE(destructible(L"C:\\", L"C:", L"C:\\w.exe"));
    CHECK_FALSE(destructible(L"c:\\", L"C:", L"x"));
    CHECK_FALSE(destructible(L"C:\\", L"c:", L"x"));
    CHECK_FALSE(destructible(L"E:\\", L"C:", L"e:\\w.exe")); // the drive this program runs from
    CHECK_FALSE(destructible(L"", L"C:", L"x"));             // EFI, recovery: no letter
    CHECK_FALSE(destructible(L"D:\\mnt\\", L"C:", L"x"));    // mounted in a folder
    CHECK_FALSE(destructible(L"A:\\", L"C:", L"x"));
    CHECK_FALSE(destructible(L"D:/", L"C:", L"x"));
    CHECK_FALSE(destructible(L"\\\\?\\", L"C:", L"x"));
}

TEST_CASE("a typed size is digits and one separator", "[disks]") {
    CHECK(gigabytes(L"1,5") == 3ULL << 29);
    CHECK(gigabytes(L" 2.0 ") == 2ULL << 30);
    CHECK(gigabytes(L"100") == 100ULL << 30);
    CHECK(gigabytes(L".5") == 1ULL << 29);
    for (const wchar_t* bad : {L"", L" ", L"-1", L"0", L"0.001", L"1; format c:", L"inf", L"nan", L"1e3", L"1.2.3", L"1,2,3", L".", L"10000000", L"99999999999999999999",
             L"5 GB", L"+5", L"0x10"}) {
        CHECK_FALSE(gigabytes(bad));
    }
}

TEST_CASE("a typed drive letter", "[disks]") {
    CHECK(mount_point(L" d: ") == L"D:\\");
    CHECK(mount_point(L"Z") == L"Z:\\");
    CHECK(mount_point(L"e:\\") == L"E:\\");
    for (const wchar_t* bad : {L"", L"a", L"B:", L"dd", L"1", L"\u0451", L"d e", L":"}) {
        CHECK_FALSE(mount_point(bad));
    }
    CHECK(confirms(L" d ", L'D'));
    CHECK(confirms(L"D", L'D'));
    CHECK_FALSE(confirms(L"", L'D'));
    CHECK_FALSE(confirms(L"E", L'D'));
    CHECK_FALSE(confirms(L"DD", L'D'));
    CHECK_FALSE(confirms(L"D:", L'D'));
}

TEST_CASE("the storage commands hold only a letter and numbers", "[disks]") {
    CHECK(remove_command(L'D') == L"Remove-Partition -DriveLetter D -Confirm:$false");
    CHECK(resize_command(L'E', 1234) == L"Resize-Partition -DriveLetter E -Size 1234");
    CHECK(create_command(2, std::nullopt) == L"New-Partition -DiskNumber 2 -UseMaximumSize -AssignDriveLetter | Format-Volume -FileSystem NTFS -Confirm:$false");
    CHECK(create_command(0, 5) == L"New-Partition -DiskNumber 0 -Size 5 -AssignDriveLetter | Format-Volume -FileSystem NTFS -Confirm:$false");
    const std::wstring args = powershell_arguments(L"X");
    CHECK(args == L"-NoProfile -NonInteractive -Command \"$ErrorActionPreference='Stop'; [Console]::OutputEncoding=[Text.Encoding]::UTF8; try { X | Out-Null } catch "
                  L"{ [Console]::Out.Write($_.Exception.Message); exit 1 }\"");
    CHECK(failure_reason(L"  The size is not\r\nsupported.\t \n") == L"The size is not supported.");
    CHECK(failure_reason(L" \r\n").empty());
    CHECK(failure_reason(std::wstring(1000, L'x')).size() == 401);
    CHECK(failure_reason(L"a\x01" L"b") == L"ab");
    // none of the commands brings a quote of its own, so the quoting above holds
    for (const std::wstring& c : {remove_command(L'D'), resize_command(L'D', 1), create_command(1, 1)}) {
        CHECK(c.find(L'"') == std::wstring::npos);
    }
}
