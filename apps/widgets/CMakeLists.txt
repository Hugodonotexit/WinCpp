wincpp_add_exe(wincpp-widgets WIN32 main.cpp)
target_link_libraries(wincpp-widgets PRIVATE wincpp-ui user32 gdi32 iphlpapi winspool shell32 ole32)
