add_library(wincpp-switch-core STATIC switchcore.cpp)
wincpp_target_defaults(wincpp-switch-core)
target_include_directories(wincpp-switch-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

wincpp_add_exe(wincpp-switch WIN32 main.cpp)
target_link_libraries(wincpp-switch PRIVATE wincpp-switch-core wincpp-taskbar-core wincpp-ui user32 gdi32 dwmapi)
