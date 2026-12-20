add_library(wincpp-devices-rules STATIC devrules.cpp)
wincpp_target_defaults(wincpp-devices-rules)
target_include_directories(wincpp-devices-rules PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-devices-rules PUBLIC wincpp-common)

wincpp_add_exe(wincpp-devices WIN32 main.cpp)
target_link_libraries(wincpp-devices PRIVATE wincpp-devices-rules wincpp-ui setupapi cfgmgr32 newdev)
