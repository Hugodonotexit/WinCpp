add_library(wincpp-taskmgr-core STATIC procs.cpp tables.cpp perf.cpp usage.cpp procrules.cpp hints.cpp suspect.cpp boost.cpp)
wincpp_target_defaults(wincpp-taskmgr-core)
target_include_directories(wincpp-taskmgr-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-taskmgr-core PUBLIC wincpp-common PRIVATE user32)

# services and startup entries: Settings has a page of the latter
add_library(wincpp-autostart STATIC autostart.cpp)
wincpp_target_defaults(wincpp-autostart)
target_link_libraries(wincpp-autostart PUBLIC wincpp-taskmgr-core PRIVATE advapi32)

wincpp_add_exe(wincpp-taskmgr WIN32 main.cpp system.cpp sampler.cpp perfview.cpp appinfo.cpp sigcheck.cpp netuse.cpp boostsys.cpp)
target_link_libraries(wincpp-taskmgr PRIVATE wincpp-autostart wincpp-taskmgr-core wincpp-ui ntdll shell32 advapi32 pdh psapi gdi32 version comctl32 wintrust dxgi)
