#include <catch2/catch_test_macros.hpp>

#include <array>
#include <string>
#include <vector>

#include <windows.h>

#include <wincpp/together.h>

using namespace wincpp;

TEST_CASE("the first installed background program hosts the others", "[together]") {
    using Flags = std::array<bool, 4>;
    const auto all = together::plan(0, Flags{true, true, true, true});
    CHECK_FALSE(all.hand_to);
    CHECK(all.run == std::vector<std::size_t>{3, 2, 1, 0});
    CHECK(together::plan(1, Flags{true, true, true, true}).hand_to == 0);
    CHECK(together::plan(3, Flags{true, true, true, true}).hand_to == 0);
    CHECK(together::plan(1, Flags{false, true, true, true}).run == std::vector<std::size_t>{3, 2, 1});
    CHECK(together::plan(3, Flags{false, true, false, true}).hand_to == 1);
    CHECK(together::plan(1, Flags{false, true, false, true}).run == std::vector<std::size_t>{3, 1});
    CHECK(together::plan(2, Flags{}).run == std::vector<std::size_t>{2});
    CHECK_FALSE(together::plan(2, Flags{}).hand_to);
    CHECK(together::plan(3, Flags{false, false, false, true}).run == std::vector<std::size_t>{3});
}

namespace {
std::vector<std::string> log_lines;
HWND windows[3] = {};

LRESULT CALLBACK fake_proc(HWND h, UINT message, WPARAM wp, LPARAM lp) {
    if (message == WM_DESTROY) {
        for (int i = 0; i < 3; ++i) {
            if (windows[i] == h) {
                log_lines.push_back("left " + std::to_string(i));
                windows[i] = nullptr;
            }
        }
        together::leave();
        return 0;
    }
    return DefWindowProcW(h, message, wp, lp);
}

int fake(int number, HINSTANCE instance, const wchar_t* arguments, int value) {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = fake_proc;
    wc.hInstance = instance;
    wc.lpszClassName = L"WinCppTestsTogether";
    RegisterClassW(&wc);
    windows[number] = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, nullptr);
    REQUIRE(windows[number] != nullptr);
    std::string options;
    for (const wchar_t* c = arguments; *c != 0; ++c) {
        options += static_cast<char>(*c);
    }
    log_lines.push_back("up " + std::to_string(number) + " [" + options + "]");
    const int code = together::loop();
    log_lines.push_back("down " + std::to_string(number) + " code " + std::to_string(code));
    return value;
}

int first(HINSTANCE instance, const wchar_t* arguments) { return fake(0, instance, arguments, 10); }
int early(HINSTANCE, const wchar_t*) { log_lines.push_back("early"); return 5; }
int last(HINSTANCE instance, const wchar_t* arguments) { return fake(2, instance, arguments, 30); }

int closes_at_start(HINSTANCE instance, const wchar_t* arguments) {
    WNDCLASSW wc = {};
    wc.lpfnWndProc = fake_proc;
    wc.hInstance = instance;
    wc.lpszClassName = L"WinCppTestsTogether";
    RegisterClassW(&wc);
    windows[1] = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, nullptr);
    DestroyWindow(windows[1]);
    (void)arguments;
    const int code = together::loop();
    log_lines.push_back("down 1 code " + std::to_string(code));
    return 20;
}
} // namespace

TEST_CASE("the background process names match their window classes", "[together]") {
    CHECK(std::wstring_view(together::kPrograms[0].window) == L"WinCppLauncher");
    CHECK(std::wstring_view(together::kPrograms[1].window) == L"WinCppClip");
    CHECK(std::wstring_view(together::kPrograms[2].window) == L"WinCppSnap");
    CHECK(std::wstring_view(together::kPrograms[3].window) == L"WinCppSwitch");
}

TEST_CASE("background programs share one message loop", "[together]") {
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    const std::array<together::Start, 3> starts = {first, early, last};
    together::Plan alone;
    alone.run = {2};
    log_lines.clear();
    SetTimer(nullptr, 0, 10, [](HWND, UINT, UINT_PTR id, DWORD) {
        KillTimer(nullptr, id);
        if (windows[2] != nullptr) DestroyWindow(windows[2]);
    });
    CHECK(together::run(instance, L"--stay", starts, 2, alone) == 30);
    CHECK(log_lines == std::vector<std::string>{"up 2 [--stay]", "left 2", "down 2 code 0"});

    log_lines.clear();
    together::Plan three;
    three.run = {2, 1, 0};
    SetTimer(nullptr, 0, 10, [](HWND, UINT, UINT_PTR id, DWORD) {
        KillTimer(nullptr, id);
        DestroyWindow(windows[2]);
        SetTimer(nullptr, 0, 10, [](HWND, UINT, UINT_PTR again, DWORD) {
            KillTimer(nullptr, again);
            DestroyWindow(windows[0]);
        });
    });
    CHECK(together::run(instance, L"", starts, 0, three) == 10);
    CHECK(log_lines == std::vector<std::string>{"up 2 []", "early", "up 0 []", "left 2", "left 0", "down 0 code 0", "down 2 code 0"});

    log_lines.clear();
    const std::array<together::Start, 3> with_closed = {first, closes_at_start, last};
    SetTimer(nullptr, 0, 10, [](HWND, UINT, UINT_PTR id, DWORD) {
        KillTimer(nullptr, id);
        DestroyWindow(windows[2]);
        DestroyWindow(windows[0]);
    });
    CHECK(together::run(instance, L"", with_closed, 0, three) == 10);
    CHECK(log_lines == std::vector<std::string>{"up 2 []", "left 1", "up 0 []", "left 2", "left 0", "down 0 code 0", "down 1 code 0", "down 2 code 0"});

    log_lines.clear();
    const std::array<together::Start, 3> none = {early, early, early};
    CHECK(together::run(instance, L"", none, 0, three) == 5);
    CHECK(log_lines == std::vector<std::string>{"early", "early", "early"});
}
