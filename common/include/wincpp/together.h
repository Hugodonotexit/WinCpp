// Background-only shell helpers in one process. The first installed program hosts the others.
#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include <windows.h>

namespace wincpp::together {

struct Program {
    std::wstring_view component, exe;
    const wchar_t* window;
};

inline constexpr std::array<Program, 4> kPrograms = {{
    {L"launcher", L"wincpp-launcher.exe", L"WinCppLauncher"},
    {L"clip", L"wincpp-clip.exe", L"WinCppClip"},
    {L"snap", L"wincpp-snap.exe", L"WinCppSnap"},
    {L"switch", L"wincpp-switch.exe", L"WinCppSwitch"},
}};

inline constexpr std::wstring_view kQuiet = L"--together";

struct Plan {
    std::optional<std::size_t> hand_to;
    std::vector<std::size_t> run;
};

Plan plan(std::size_t own, std::span<const bool> installed);
using Start = int (*)(HINSTANCE instance, const wchar_t* arguments);
int main(HINSTANCE instance, const wchar_t* arguments, std::span<const Start> starts, std::size_t own);
int run(HINSTANCE instance, const wchar_t* arguments, std::span<const Start> starts, std::size_t own, const Plan& todo);
int loop();
void leave();

} // namespace wincpp::together
