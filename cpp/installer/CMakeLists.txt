# The install logic is a library of its own so that the tests can run it against a temporary folder.
add_library(wincpp-installer-core STATIC install.cpp restore_point.cpp)
wincpp_target_defaults(wincpp-installer-core)
target_include_directories(wincpp-installer-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-installer-core PUBLIC wincpp-common PRIVATE ole32 advapi32)

wincpp_add_exe(wincpp-installer main.cpp)
target_link_libraries(wincpp-installer PRIVATE wincpp-installer-core)
