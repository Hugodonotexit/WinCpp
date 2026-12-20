wincpp_add_exe(wincpp-diskmap WIN32 main.cpp)
target_link_libraries(wincpp-diskmap PRIVATE user32 gdi32 dwmapi shell32)
