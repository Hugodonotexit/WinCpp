add_library(wincpp-clip-core STATIC clipcore.cpp)
wincpp_target_defaults(wincpp-clip-core)
target_include_directories(wincpp-clip-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

add_library(wincpp-clip-app STATIC main.cpp)
wincpp_target_defaults(wincpp-clip-app)
target_include_directories(wincpp-clip-app PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-clip-app PUBLIC wincpp-common wincpp-clip-core wincpp-ui user32 gdi32 shell32)

wincpp_add_exe(wincpp-clip WIN32 exe.cpp)
target_link_libraries(wincpp-clip PRIVATE wincpp-clip-app wincpp-snap-app wincpp-switch-app)
