#include <array>
#include <windows.h>
#include <wincpp/together.h>
#include "switchapp.h"
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR arguments, int) {
    constexpr std::array<wincpp::together::Start, 4> starts = {
        nullptr, nullptr, nullptr, wincpp::switcher::start
    };
    return wincpp::together::main(instance, arguments, starts, 3);
}
