add_library(wincpp-snap-core STATIC snapcore.cpp)
wincpp_target_defaults(wincpp-snap-core)
target_include_directories(wincpp-snap-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

wincpp_add_exe(wincpp-snap WIN32 main.cpp)
target_link_libraries(wincpp-snap PRIVATE wincpp-snap-core wincpp-ui user32 gdi32 advapi32 dwmapi)
