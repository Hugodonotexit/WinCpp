add_library(wincpp-switch-core STATIC switchcore.cpp)
wincpp_target_defaults(wincpp-switch-core)
target_include_directories(wincpp-switch-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

# The program as a library: its own exe and the exes that run it beside themselves link it (wincpp/together.h).
add_library(wincpp-switch-app STATIC main.cpp)
wincpp_target_defaults(wincpp-switch-app)
target_link_libraries(wincpp-switch-app PUBLIC wincpp-common wincpp-switch-core wincpp-taskbar-core wincpp-ui user32 gdi32 dwmapi)

wincpp_add_exe(wincpp-switch WIN32 exe.cpp)
target_link_libraries(wincpp-switch PRIVATE wincpp-switch-app wincpp-volume-app)
