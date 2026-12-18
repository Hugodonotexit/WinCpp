add_library(wincpp-disks-rules STATIC diskrules.cpp)
wincpp_target_defaults(wincpp-disks-rules)
target_include_directories(wincpp-disks-rules PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

wincpp_add_exe(wincpp-disks WIN32 main.cpp)
target_link_libraries(wincpp-disks PRIVATE wincpp-disks-rules wincpp-ui shell32)
