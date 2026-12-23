// wincpp-launcher.exe: the program itself is in main.cpp. Started plainly where the others that wait in the background
// are installed beside it, it runs those that come after it in together::kPrograms in this process as well.
#include <array>

#include <windows.h>

#include <wincpp/together.h>

#include "clipapp.h"
#include "launcherapp.h"
#include "snapapp.h"
#include "switchapp.h"
#include "volumeapp.h"

int WINAPI wWinMain(_In_ HINSTANCE instance, _In_opt_ HINSTANCE, _In_ PWSTR arguments, _In_ int) {
    constexpr std::array<wincpp::together::Start, 5> starts = {wincpp::launcher::start, wincpp::clip::start, wincpp::snap::start, wincpp::switcher::start, wincpp::volume::start};
    return wincpp::together::main(instance, arguments, starts, 0);
}
