// wincpp-volume.exe: the program itself is in main.cpp. It is the last in together::kPrograms, so it runs no others:
// started plainly where one of those is installed beside it, that one runs this program in its process.
#include <array>

#include <windows.h>

#include <wincpp/together.h>

#include "volumeapp.h"

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ PWSTR arguments, _In_ int) {
    constexpr std::array<wincpp::together::Start, 5> starts = {nullptr, nullptr, nullptr, nullptr, wincpp::volume::start};
    return wincpp::together::main(instance, arguments, starts, 4);
}
