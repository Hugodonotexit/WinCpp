# Extensions. The core is what the taskbar and the file manager need: the manifest and what is installed.
add_library(wincpp-ext-core STATIC extcore.cpp)
wincpp_target_defaults(wincpp-ext-core)
target_include_directories(wincpp-ext-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-ext-core PUBLIC wincpp-common PRIVATE user32 shell32 ole32)

# Fetching, installing and removing: Settings and the command line.
add_library(wincpp-ext-store STATIC extstore.cpp)
wincpp_target_defaults(wincpp-ext-store)
target_link_libraries(wincpp-ext-store PUBLIC wincpp-ext-core PRIVATE wincpp-ui wincpp-update wincpp-files-zip)

wincpp_add_exe(wincpp-ext main.cpp)
target_link_libraries(wincpp-ext PRIVATE wincpp-ext-store)
