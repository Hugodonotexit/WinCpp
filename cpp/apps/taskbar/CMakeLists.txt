add_library(wincpp-taskbar-core STATIC barcore.cpp)
wincpp_target_defaults(wincpp-taskbar-core)
target_include_directories(wincpp-taskbar-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-taskbar-core PUBLIC wincpp-common)

wincpp_add_exe(wincpp-taskbar WIN32 main.cpp startmenu.cpp)
target_link_libraries(wincpp-taskbar PRIVATE wincpp-taskbar-core wincpp-ui shell32 dwmapi ole32 oleaut32 comctl32 powrprof)
