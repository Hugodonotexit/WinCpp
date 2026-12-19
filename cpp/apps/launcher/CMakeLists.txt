# What a typed text gives is a library of its own so that the tests can link it.
add_library(wincpp-launcher-core STATIC launchcore.cpp)
wincpp_target_defaults(wincpp-launcher-core)
target_include_directories(wincpp-launcher-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-launcher-core PUBLIC wincpp-common wincpp-calc-core)

wincpp_add_exe(wincpp-launcher WIN32 main.cpp)
target_link_libraries(wincpp-launcher PRIVATE wincpp-launcher-core wincpp-ui shell32 ole32 dwmapi comctl32)
