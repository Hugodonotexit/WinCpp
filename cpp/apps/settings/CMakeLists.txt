# The page model and the installed-programs logic are a library of their own so that the tests can link them.
add_library(wincpp-settings-core STATIC setmodel.cpp setapps.cpp setdisplay.cpp setwifi.cpp setradio.cpp)
wincpp_target_defaults(wincpp-settings-core)
target_include_directories(wincpp-settings-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-settings-core PUBLIC wincpp-common)

wincpp_add_exe(wincpp-settings WIN32 main.cpp rowsview.cpp sysinfo.cpp audio.cpp power.cpp display.cpp net.cpp wifi.cpp radios.cpp)
target_link_libraries(wincpp-settings PRIVATE wincpp-settings-core wincpp-ui advapi32 shell32 ole32 powrprof iphlpapi ws2_32)
# wlanapi.dll is missing on Windows Server without the wireless feature: loaded on first use, after a check
target_link_libraries(wincpp-settings PRIVATE wlanapi delayimp)
target_link_options(wincpp-settings PRIVATE /DELAYLOAD:wlanapi.dll)
# radios.cpp uses Windows' WinRT interfaces through the C++/WinRT headers of the Windows SDK
target_link_libraries(wincpp-settings PRIVATE WindowsApp)
