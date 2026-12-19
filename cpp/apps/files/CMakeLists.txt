add_library(wincpp-files-core STATIC filecore.cpp)
wincpp_target_defaults(wincpp-files-core)
target_include_directories(wincpp-files-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-files-core PUBLIC wincpp-common)

wincpp_add_exe(wincpp-files WIN32 main.cpp fileops.cpp)
target_link_libraries(wincpp-files PRIVATE wincpp-files-core wincpp-ui shell32 ole32 comctl32)
