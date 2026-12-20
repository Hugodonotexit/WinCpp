add_library(wincpp-files-core STATIC filecore.cpp)
wincpp_target_defaults(wincpp-files-core)
target_include_directories(wincpp-files-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-files-core PUBLIC wincpp-common)

# The Recycle Bin's folders, read and changed without Explorer.
add_library(wincpp-files-bin STATIC bin.cpp)
wincpp_target_defaults(wincpp-files-bin)
target_include_directories(wincpp-files-bin PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-files-bin PUBLIC wincpp-files-core PRIVATE advapi32)

# The shell's file operations are a library of their own: the desktop uses them too.
add_library(wincpp-files-ops STATIC fileops.cpp)
wincpp_target_defaults(wincpp-files-ops)
target_include_directories(wincpp-files-ops PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-files-ops PUBLIC wincpp-common PRIVATE shell32 ole32)

wincpp_add_exe(wincpp-files WIN32 main.cpp)
target_link_libraries(wincpp-files PRIVATE wincpp-files-core wincpp-files-ops wincpp-files-bin wincpp-ui shell32 ole32 comctl32 mpr shlwapi)
