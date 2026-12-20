# The arithmetic is a library of its own so that the tests can link it.
add_library(wincpp-calc-core STATIC calc.cpp)
wincpp_target_defaults(wincpp-calc-core)
target_include_directories(wincpp-calc-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-calc-core PUBLIC wincpp-common)

wincpp_add_exe(wincpp-calc WIN32 main.cpp)
target_link_libraries(wincpp-calc PRIVATE wincpp-calc-core wincpp-ui)
