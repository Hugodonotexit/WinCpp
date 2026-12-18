# The rules (what is changed) are a library of their own so that the tests can link them.
add_library(wincpp-debloat-rules STATIC rules.cpp)
wincpp_target_defaults(wincpp-debloat-rules)
target_include_directories(wincpp-debloat-rules PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-debloat-rules PUBLIC wincpp-common)

wincpp_add_exe(wincpp-debloat main.cpp)
target_link_libraries(wincpp-debloat PRIVATE wincpp-debloat-rules)
