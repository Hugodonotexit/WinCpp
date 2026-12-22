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

set(WINCPP_MODS_URL "" CACHE STRING "https address of the folder with reviewed.txt, reviewed.sig and the reviewed mods")
# The app is a library so the other background apps can host it in the same process.
add_library(wincpp-launcher-app STATIC main.cpp modhost.cpp modreview.cpp modswindow.cpp)
wincpp_target_defaults(wincpp-launcher-app)
target_compile_options(wincpp-launcher-app PRIVATE /bigobj)
target_include_directories(wincpp-launcher-app PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(wincpp-launcher-app PRIVATE "WINCPP_MODS_URL=\"${WINCPP_MODS_URL}\"")
target_link_libraries(wincpp-launcher-app PUBLIC wincpp-common wincpp-update wincpp-launcher-core wincpp-launcher-mods wincpp-search-files wincpp-ui shell32 ole32 dwmapi comctl32)

wincpp_add_exe(wincpp-launcher WIN32 exe.cpp)
target_link_libraries(wincpp-launcher PRIVATE wincpp-launcher-app wincpp-clip-app wincpp-snap-app wincpp-switch-app)
