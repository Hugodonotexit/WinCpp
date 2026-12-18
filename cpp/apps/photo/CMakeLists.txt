# Decoding and scaling are a library of their own so that the tests can link them.
add_library(wincpp-photo-image STATIC image.cpp)
wincpp_target_defaults(wincpp-photo-image)
target_include_directories(wincpp-photo-image PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-photo-image PUBLIC wincpp-common PRIVATE windowscodecs ole32)

wincpp_add_exe(wincpp-photo WIN32 main.cpp)
target_link_libraries(wincpp-photo PRIVATE wincpp-photo-image user32 gdi32 dwmapi shell32 shlwapi)
