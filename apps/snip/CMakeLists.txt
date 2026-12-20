add_library(wincpp-snip-core STATIC snipcore.cpp)
wincpp_target_defaults(wincpp-snip-core)
target_include_directories(wincpp-snip-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

wincpp_add_exe(wincpp-snip WIN32 main.cpp)
target_link_libraries(wincpp-snip PRIVATE wincpp-snip-core wincpp-ui user32 gdi32 shell32 ole32 windowscodecs)
