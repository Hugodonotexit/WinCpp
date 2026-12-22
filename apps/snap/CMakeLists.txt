add_library(wincpp-snap-core STATIC snapcore.cpp)
wincpp_target_defaults(wincpp-snap-core)
target_include_directories(wincpp-snap-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

add_library(wincpp-snap-app STATIC main.cpp)
wincpp_target_defaults(wincpp-snap-app)
target_include_directories(wincpp-snap-app PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-snap-app PUBLIC wincpp-common wincpp-snap-core wincpp-ui user32 gdi32 advapi32 dwmapi)

wincpp_add_exe(wincpp-snap WIN32 exe.cpp)
target_link_libraries(wincpp-snap PRIVATE wincpp-snap-app wincpp-switch-app)
