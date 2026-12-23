add_library(wincpp-openwith-core STATIC openwithcore.cpp)
wincpp_target_defaults(wincpp-openwith-core)
target_include_directories(wincpp-openwith-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

wincpp_add_exe(wincpp-openwith WIN32 main.cpp)
target_link_libraries(wincpp-openwith PRIVATE wincpp-openwith-core wincpp-files-ops wincpp-ui user32 gdi32 shell32 ole32 shlwapi comctl32)
