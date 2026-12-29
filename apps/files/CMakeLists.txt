add_library(wincpp-files-core STATIC filecore.cpp)
wincpp_target_defaults(wincpp-files-core)
target_include_directories(wincpp-files-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-files-core PUBLIC wincpp-common)

# The Recycle Bin's folders, read and changed without Explorer.
add_library(wincpp-files-bin STATIC bin.cpp)
wincpp_target_defaults(wincpp-files-bin)
target_include_directories(wincpp-files-bin PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-files-bin PUBLIC wincpp-files-core PRIVATE advapi32)

# What the "New" menu offers.
add_library(wincpp-files-new STATIC newkinds.cpp)
wincpp_target_defaults(wincpp-files-new)
target_include_directories(wincpp-files-new PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-files-new PUBLIC wincpp-common PRIVATE shell32 shlwapi ole32)

# The shell's file operations are a library of their own: the desktop uses them too.
add_library(wincpp-files-ops STATIC fileops.cpp)
wincpp_target_defaults(wincpp-files-ops)
target_include_directories(wincpp-files-ops PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-files-ops PUBLIC wincpp-common wincpp-files-new PRIVATE wincpp-files-core wincpp-ui shell32 ole32 shlwapi)

# The ZIP writer: files are compressed on every core at once.
find_package(ZLIB REQUIRED)
add_library(wincpp-files-zip STATIC zipfile.cpp)
wincpp_target_defaults(wincpp-files-zip)
target_include_directories(wincpp-files-zip PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-files-zip PUBLIC wincpp-common PRIVATE ZLIB::ZLIB)

wincpp_add_exe(wincpp-files WIN32 main.cpp pictures.cpp packbox.cpp)
# the sanitizer build gives every function a section of its own: main.cpp passes the plain object format's limit
target_compile_options(wincpp-files PRIVATE /bigobj)
target_link_libraries(wincpp-files PRIVATE wincpp-files-core wincpp-files-ops wincpp-files-bin wincpp-files-zip wincpp-ext-core wincpp-ui shell32 ole32 comctl32 mpr shlwapi imm32 gdi32 msimg32)
