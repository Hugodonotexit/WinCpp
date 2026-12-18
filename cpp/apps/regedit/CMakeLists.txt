# The value rules and the search are a library of their own so that the tests can link them; reg.cpp is the part
# that touches the registry, and the tests run it only against a key of their own.
add_library(wincpp-regedit-core STATIC values.cpp reg.cpp)
wincpp_target_defaults(wincpp-regedit-core)
target_include_directories(wincpp-regedit-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-regedit-core PUBLIC wincpp-common PRIVATE user32 advapi32)

wincpp_add_exe(wincpp-regedit WIN32 main.cpp)
target_link_libraries(wincpp-regedit PRIVATE wincpp-regedit-core wincpp-ui)
