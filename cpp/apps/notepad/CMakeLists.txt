# Encodings, file keys and replacing are a library of their own so that the tests can link them.
add_library(wincpp-notepad-core STATIC doc.cpp)
wincpp_target_defaults(wincpp-notepad-core)
target_include_directories(wincpp-notepad-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-notepad-core PRIVATE user32)

wincpp_add_exe(wincpp-notepad WIN32 main.cpp)
target_link_libraries(wincpp-notepad PRIVATE wincpp-notepad-core wincpp-ui user32 gdi32 comdlg32 shell32)
