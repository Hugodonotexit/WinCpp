add_library(wincpp-clip-core STATIC clipcore.cpp)
wincpp_target_defaults(wincpp-clip-core)
target_include_directories(wincpp-clip-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

wincpp_add_exe(wincpp-clip WIN32 main.cpp)
target_link_libraries(wincpp-clip PRIVATE wincpp-clip-core wincpp-ui user32 gdi32 shell32)
