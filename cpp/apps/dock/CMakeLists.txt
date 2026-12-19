wincpp_add_exe(wincpp-dock WIN32 main.cpp)
target_link_libraries(wincpp-dock PRIVATE wincpp-ui user32 gdi32)
