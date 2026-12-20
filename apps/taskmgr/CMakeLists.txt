add_library(wincpp-taskmgr-core STATIC procs.cpp tables.cpp perf.cpp usage.cpp procrules.cpp hints.cpp suspect.cpp boost.cpp)
wincpp_target_defaults(wincpp-taskmgr-core)
target_include_directories(wincpp-taskmgr-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-taskmgr-core PUBLIC wincpp-common PRIVATE user32)

wincpp_add_exe(wincpp-taskmgr WIN32 main.cpp system.cpp autostart.cpp sampler.cpp perfview.cpp appinfo.cpp sigcheck.cpp netuse.cpp boostsys.cpp)
target_link_libraries(wincpp-taskmgr PRIVATE wincpp-taskmgr-core wincpp-ui ntdll shell32 advapi32 pdh psapi gdi32 version comctl32 wintrust dxgi)
