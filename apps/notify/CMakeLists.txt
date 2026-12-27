add_library(wincpp-notify-core STATIC history.cpp)
wincpp_target_defaults(wincpp-notify-core)
target_include_directories(wincpp-notify-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

wincpp_add_exe(wincpp-notify WIN32 main.cpp card.cpp centre.cpp toasts.cpp)
target_link_libraries(wincpp-notify PRIVATE wincpp-notify-core wincpp-ui shell32 dwmapi ole32 version winsqlite3 delayimp)
target_link_options(wincpp-notify PRIVATE /DELAYLOAD:winsqlite3.dll) # only the centre reads Windows' list
