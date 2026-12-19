# What a typed text gives is a library of its own so that the tests can link it.
add_library(wincpp-launcher-core STATIC launchcore.cpp modcore.cpp runcore.cpp)
wincpp_target_defaults(wincpp-launcher-core)
target_include_directories(wincpp-launcher-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-launcher-core PUBLIC wincpp-common wincpp-calc-core)

# Mods run in Lua: the one part of the project that is not our own code.
find_package(Lua REQUIRED)
add_library(wincpp-launcher-mods STATIC mods.cpp)
wincpp_target_defaults(wincpp-launcher-mods)
target_include_directories(wincpp-launcher-mods SYSTEM PRIVATE ${LUA_INCLUDE_DIR})
target_link_libraries(wincpp-launcher-mods PUBLIC wincpp-launcher-core PRIVATE ${LUA_LIBRARIES})

wincpp_add_exe(wincpp-launcher WIN32 main.cpp modhost.cpp)
target_link_libraries(wincpp-launcher PRIVATE wincpp-launcher-core wincpp-launcher-mods wincpp-search-files wincpp-ui shell32 ole32 dwmapi comctl32)
