#include <array>
#include <windows.h>
#include <wincpp/together.h>
#include "clipapp.h"
#include "snapapp.h"
#include "switchapp.h"
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR arguments, int) {
    constexpr std::array<wincpp::together::Start, 4> starts = {
        nullptr, wincpp::clip::start, wincpp::snap::start, wincpp::switcher::start
    };
    return wincpp::together::main(instance, arguments, starts, 1);
}
