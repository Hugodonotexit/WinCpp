#include <catch2/catch_test_macros.hpp>

#include <array>
#include <string>
#include <vector>

#include <windows.h>

#include <wincpp/together.h>

using namespace wincpp;

TEST_CASE("the first installed program of the list runs the ones after it", "[together]") {
    using Flags = std::array<bool, 4>;
    // everything installed: the search card runs all, the others hand over to it
    auto all = together::plan(0, Flags{true, true, true, true});
    CHECK(!all.hand_to);
    CHECK(all.run == std::vector<std::size_t>{3, 2, 1, 0}); // itself last: its start may ask something first
    CHECK(together::plan(1, Flags{true, true, true, true}).hand_to == 0);
    CHECK(together::plan(3, Flags{true, true, true, true}).hand_to == 0);
    // without the search card the clipboard history is the one
    CHECK(!together::plan(1, Flags{false, true, true, true}).hand_to);
    CHECK(together::plan(1, Flags{false, true, true, true}).run == std::vector<std::size_t>{3, 2, 1});
    CHECK(together::plan(3, Flags{false, true, false, true}).hand_to == 1);
    CHECK(together::plan(1, Flags{false, true, false, true}).run == std::vector<std::size_t>{3, 1});
    // alone, as in a build folder: only itself, whether it is marked or not
    CHECK(together::plan(2, Flags{}).run == std::vector<std::size_t>{2});
    CHECK(!together::plan(2, Flags{}).hand_to);
    CHECK(together::plan(3, Flags{false, false, false, true}).run == std::vector<std::size_t>{3});
}

namespace {

std::vector<std::string> g_log;
HWND g_windows[3] = {};

LRESULT CALLBACK fake_proc(HWND h, UINT message, WPARAM wp, LPARAM lp) {
    if (message == WM_DESTROY) {
        for (int i = 0; i < 3; ++i) {
            if (g_windows[i] == h) {
                g_log.push_back("left " + std::to_string(i));
                g_windows[i] = nullptr;
            }
        }
        together::leave();
        return 0;
    }
    return DefWindowProcW(h, message, wp, lp);
}

/// A program as the real ones are: a window, then the loop, then what comes after the loop.
int fake(int number, HINSTANCE instance, const wchar_t* arguments, int value) {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = fake_proc;
    wc.hInstance = instance;
    wc.lpszClassName = L"WinCppTestsTogether";
    RegisterClassW(&wc);
    g_windows[number] = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, nullptr);
    REQUIRE(g_windows[number] != nullptr);
    std::string options;
    for (const wchar_t* c = arguments; *c != 0; ++c) {
        options += static_cast<char>(*c); // plain ASCII here
    }
    g_log.push_back("up " + std::to_string(number) + " [" + options + "]");
    const int code = together::loop();
    g_log.push_back("down " + std::to_string(number) + " code " + std::to_string(code));
    return value;
}

int first(HINSTANCE instance, const wchar_t* arguments) {
    return fake(0, instance, arguments, 10);
}
int early(HINSTANCE, const wchar_t*) {
    g_log.push_back("early"); // a copy runs already: it never waits
    return 5;
}
int last(HINSTANCE instance, const wchar_t* arguments) {
    return fake(2, instance, arguments, 30);
}
int closes_at_start(HINSTANCE instance, const wchar_t* arguments) {
    // its key is taken: the window goes before the loop, as the search card's does. The others must stay
    WNDCLASSW wc = {};
    wc.lpfnWndProc = fake_proc;
    wc.hInstance = instance;
    wc.lpszClassName = L"WinCppTestsTogether";
    RegisterClassW(&wc);
    g_windows[1] = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, nullptr);
    DestroyWindow(g_windows[1]);
    (void)arguments;
    const int code = together::loop();
    g_log.push_back("down 1 code " + std::to_string(code));
    return 20;
}

} // namespace

TEST_CASE("the list names the windows the programs keep", "[together]") {
    // the same names as in each program's main.cpp: a quiet start looks for them
    CHECK(std::wstring_view(together::kPrograms[0].window) == L"WinCppLauncher");
    CHECK(std::wstring_view(together::kPrograms[1].window) == L"WinCppClip");
    CHECK(std::wstring_view(together::kPrograms[2].window) == L"WinCppSnap");
    CHECK(std::wstring_view(together::kPrograms[3].window) == L"WinCppSwitch");
    CHECK(std::wstring_view(together::kPrograms[4].window) == L"WinCppVolume");
}

TEST_CASE("programs started together share one loop, which ends when the last has left", "[together]") {
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    const std::array<together::Start, 3> starts = {first, early, last};

    // alone, with its options
    g_log.clear();
    together::Plan alone;
    alone.run = {2};
    {
        // a timer closes it once it is up
        const UINT_PTR timer = SetTimer(nullptr, 0, 10, [](HWND, UINT, UINT_PTR id, DWORD) {
            KillTimer(nullptr, id);
            if (g_windows[2] != nullptr) {
                DestroyWindow(g_windows[2]);
            }
        });
        REQUIRE(timer != 0);
        CHECK(together::run(instance, L"--stay", starts, 2, alone) == 30);
    }
    CHECK(g_log == std::vector<std::string>{"up 2 [--stay]", "left 2", "down 2 code 0"});

    // three, the one in the middle never waiting: the others get no options, the own one its own
    g_log.clear();
    together::Plan three;
    three.run = {2, 1, 0};
    SetTimer(nullptr, 0, 10, [](HWND, UINT, UINT_PTR id, DWORD) {
        KillTimer(nullptr, id);
        DestroyWindow(g_windows[2]); // the first to go: the loop must go on for the other
        SetTimer(nullptr, 0, 10, [](HWND, UINT, UINT_PTR again, DWORD) {
            KillTimer(nullptr, again);
            DestroyWindow(g_windows[0]);
        });
    });
    CHECK(together::run(instance, L"", starts, 0, three) == 10);
    CHECK(g_log == std::vector<std::string>{"up 2 []", "early", "up 0 []", "left 2", "left 0", "down 0 code 0", "down 2 code 0"});

    // one whose window goes during its start: it does not take the others with it
    g_log.clear();
    const std::array<together::Start, 3> with_closed = {first, closes_at_start, last};
    SetTimer(nullptr, 0, 10, [](HWND, UINT, UINT_PTR id, DWORD) {
        KillTimer(nullptr, id);
        DestroyWindow(g_windows[2]);
        DestroyWindow(g_windows[0]);
    });
    CHECK(together::run(instance, L"", with_closed, 0, three) == 10);
    CHECK(g_log == std::vector<std::string>{"up 2 []", "left 1", "up 0 []", "left 2", "left 0", "down 0 code 0", "down 1 code 0", "down 2 code 0"});

    // nobody waits: it comes back at once
    g_log.clear();
    const std::array<together::Start, 3> none = {early, early, early};
    CHECK(together::run(instance, L"", none, 0, three) == 5);
    CHECK(g_log == std::vector<std::string>{"early", "early", "early"});
}
