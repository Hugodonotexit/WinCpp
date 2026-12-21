add_library(wincpp-taskbar-core STATIC barcore.cpp)
wincpp_target_defaults(wincpp-taskbar-core)
target_include_directories(wincpp-taskbar-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-taskbar-core PUBLIC wincpp-common)

add_library(wincpp-taskbar-inputs STATIC inputs.cpp)
wincpp_target_defaults(wincpp-taskbar-inputs)
target_include_directories(wincpp-taskbar-inputs PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-taskbar-inputs PUBLIC wincpp-common PRIVATE user32 imm32 ole32 oleaut32 shlwapi advapi32 uuid)

wincpp_add_exe(wincpp-taskbar WIN32 main.cpp startmenu.cpp)
target_link_libraries(wincpp-taskbar PRIVATE wincpp-taskbar-core wincpp-taskbar-inputs wincpp-ui shell32 dwmapi ole32 oleaut32 comctl32 powrprof)

target_link_libraries(wincpp-taskbar PRIVATE iphlpapi)
