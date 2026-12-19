wincpp_add_exe(wincpp-search main.cpp serve.cpp)
target_link_libraries(wincpp-search PRIVATE shell32 ole32)
