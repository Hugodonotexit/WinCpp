add_library(wincpp-desktop-core STATIC deskcore.cpp)
wincpp_target_defaults(wincpp-desktop-core)
target_include_directories(wincpp-desktop-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-desktop-core PUBLIC wincpp-common PRIVATE wincpp-files-core)

wincpp_add_exe(wincpp-desktop WIN32 main.cpp video.cpp)
target_link_libraries(wincpp-desktop PRIVATE wincpp-desktop-core wincpp-files-core wincpp-files-ops wincpp-photo-image wincpp-ui shell32 ole32 comctl32 gdi32 msimg32 mfplat mfreadwrite mfuuid d3d11 iphlpapi)

wincpp_add_exe(wincpp-shell WIN32 shell.cpp signin.cpp)
target_link_libraries(wincpp-shell PRIVATE wincpp-desktop-core user32 shell32 ole32)
