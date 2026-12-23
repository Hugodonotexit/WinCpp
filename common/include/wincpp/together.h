// The programs that wait in the background for a key or a drag (search card, clipboard history, window snapping,
// window switcher, volume bar) as one process: each of them is a window and a few messages a day, and a process of its own for
// that costs more memory than the program does. The first in the list that is installed runs the others inside
// itself, on one thread with one message loop; a program started with an option (--stay, --show, ...) or from a
// build folder, where the others are not beside it, runs alone as before.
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
    std::wstring_view component, exe; // the installer's folder and the file in it
    const wchar_t* window;            // the class of the window it keeps while it waits
};
/// In the order of who runs whom: a program runs those after it and hands over to one before it.
inline constexpr std::array<Program, 5> kPrograms = {
    {{L"launcher", L"wincpp-launcher.exe", L"WinCppLauncher"}, {L"clip", L"wincpp-clip.exe", L"WinCppClip"}, {L"snap", L"wincpp-snap.exe", L"WinCppSnap"},
        {L"switch", L"wincpp-switch.exe", L"WinCppSwitch"}, {L"volume", L"wincpp-volume.exe", L"WinCppVolume"}}};
/// The option of a start that only makes sure the program waits: no word to a copy that does already (a plain
/// second start of the search card shows its card). The sign-in tasks and a hand-over start with it.
inline constexpr std::wstring_view kQuiet = L"--together";

/// What the program at `own` does when it is started plainly and `installed` says which of the list are there.
struct Plan {
    std::optional<std::size_t> hand_to; // start that one in its place: it runs this one too
    std::vector<std::size_t> run;       // or run these here, in this order: the others first, itself last
};
Plan plan(std::size_t own, std::span<const bool> installed);

/// A program's start: what its wWinMain was. It makes its window and calls loop() where its message loop stood.
using Start = int (*)(HINSTANCE instance, const wchar_t* arguments);

/// The whole of a wWinMain. `starts`: one for each of kPrograms, nullptr for those that are not part of this exe
/// (the ones before `own`). The value is what the program's own start returned.
int main(HINSTANCE instance, const wchar_t* arguments, std::span<const Start> starts, std::size_t own);

/// The part of main() after the plan is made: starts `todo.run`, the program at `own` with `arguments` and the
/// others with none, and comes back when the loop has ended or nobody waits. Apart for the tests.
int run(HINSTANCE instance, const wchar_t* arguments, std::span<const Start> starts, std::size_t own, const Plan& todo);

/// In place of a program's message loop: starts the programs that are still to come, then runs the one loop for
/// all of them and comes back when it has ended. The value is the loop's exit code.
int loop();
/// In place of PostQuitMessage in a program's WM_DESTROY: the loop ends when the last program has left.
void leave();

} // namespace wincpp::together
