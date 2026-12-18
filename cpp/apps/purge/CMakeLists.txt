# The rules (what is junk) are a library of their own so that the tests can link them.
add_library(wincpp-purge-rules STATIC junk.cpp)
wincpp_target_defaults(wincpp-purge-rules)
target_include_directories(wincpp-purge-rules PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

wincpp_add_exe(wincpp-purge main.cpp system.cpp)
target_link_libraries(wincpp-purge PRIVATE wincpp-purge-rules runtimeobject taskschd ole32 oleaut32)
