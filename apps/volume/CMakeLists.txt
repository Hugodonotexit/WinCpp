add_library(wincpp-volume-core STATIC volumecore.cpp)
wincpp_target_defaults(wincpp-volume-core)
target_include_directories(wincpp-volume-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

# The program as a library: its own exe and the exes that run it beside themselves link it (wincpp/together.h).
# The speakers are the Settings program's module, built in as it is.
add_library(wincpp-volume-app STATIC main.cpp ../settings/audio.cpp)
wincpp_target_defaults(wincpp-volume-app)
target_include_directories(wincpp-volume-app PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../settings")
target_link_libraries(wincpp-volume-app PUBLIC wincpp-common wincpp-volume-core wincpp-ui user32 gdi32 ole32)

wincpp_add_exe(wincpp-volume WIN32 exe.cpp)
target_link_libraries(wincpp-volume PRIVATE wincpp-volume-app)
