add_library(wincpp-player-core STATIC media.cpp)
wincpp_target_defaults(wincpp-player-core)
target_include_directories(wincpp-player-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-player-core PUBLIC wincpp-common)

# wincpp-notepad-core reads the text files (subtitles, playlists) in whatever encoding they come.
wincpp_add_exe(wincpp-player WIN32 main.cpp)
target_link_libraries(wincpp-player PRIVATE wincpp-player-core wincpp-notepad-core wincpp-ui mfplay ole32 shell32)
