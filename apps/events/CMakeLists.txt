add_library(wincpp-events-core STATIC eventxml.cpp)
wincpp_target_defaults(wincpp-events-core)
target_include_directories(wincpp-events-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-events-core PRIVATE user32)

wincpp_add_exe(wincpp-events WIN32 main.cpp)
target_link_libraries(wincpp-events PRIVATE wincpp-events-core wincpp-ui wevtapi)
