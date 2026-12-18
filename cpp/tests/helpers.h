// A temporary folder and a temporary registry key for tests that touch the disk or the registry.
// Both live under names of their own and are removed again, also when the test fails.
#pragma once
#include <atomic>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

#include <windows.h>

#include <wincpp/registry.h>

namespace test {

inline std::wstring unique_name() {
    static std::atomic<unsigned> counter{0};
    return std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(++counter);
}

struct TempDir {
    std::filesystem::path path = std::filesystem::temp_directory_path() / (L"wincpp-test-" + unique_name());
    TempDir() { std::filesystem::create_directories(path); }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
};

/// HKCU\Software\WinCppTests\<unique>, created empty.
struct TempKey {
    std::wstring path = LR"(HKCU\Software\WinCppTests\)" + unique_name();
    TempKey() { (void)wincpp::reg_write(path, L"marker", wincpp::reg_dword(1)); }
    ~TempKey() {
        (void)wincpp::reg_delete_tree(path);
        (void)wincpp::reg_delete_key_if_empty(LR"(HKCU\Software\WinCppTests)");
    }
    TempKey(const TempKey&) = delete;
    TempKey& operator=(const TempKey&) = delete;
};

inline void write_text(const std::filesystem::path& file, std::string_view text) {
    std::ofstream out(file, std::ios::binary);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

inline std::string read_text(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

} // namespace test
