wincpp_add_exe(wincpp-terminal WIN32 main.cpp)
target_link_libraries(wincpp-terminal PRIVATE wincpp-ui user32 gdi32 comctl32 shell32)
