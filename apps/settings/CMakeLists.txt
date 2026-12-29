# The page model and the installed-programs logic are a library of their own so that the tests can link them.
add_library(wincpp-settings-core STATIC setmodel.cpp setapps.cpp setdisplay.cpp setwifi.cpp setradio.cpp setsecurity.cpp setmenu.cpp setnet.cpp setregion.cpp settweaks.cpp)
wincpp_target_defaults(wincpp-settings-core)
target_include_directories(wincpp-settings-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-settings-core PUBLIC wincpp-common)

wincpp_add_exe(wincpp-settings WIN32 main.cpp account.cpp rowsview.cpp homeview.cpp sysinfo.cpp audio.cpp power.cpp display.cpp extensions.cpp net.cpp wifi.cpp radios.cpp btaudio.cpp security.cpp updates.cpp ctxmenu.cpp netextras.cpp hotspot.cpp region.cpp quick.cpp machine.cpp mixer.cpp people.cpp pages.cpp packages.cpp ../panel/bright.cpp)
# the brightness of the screens is the quick settings panel's
# the Startup apps page switches entries as the task manager does; the About page asks for a newer WinCpp
target_link_libraries(wincpp-settings PRIVATE wincpp-autostart wincpp-update wincpp-ext-store)
target_link_options(wincpp-settings PRIVATE /DELAYLOAD:winhttp.dll)
target_link_libraries(wincpp-settings PRIVATE wincpp-settings-core wincpp-ui advapi32 shell32 ole32 powrprof iphlpapi ws2_32 wininet rasapi32 gdi32 gdiplus secur32 shlwapi comdlg32 setupapi winspool netapi32 dxva2 wbemuuid version)
# wlanapi.dll is missing on Windows Server without the wireless feature: loaded on first use, after a check
target_link_libraries(wincpp-settings PRIVATE wlanapi delayimp)
target_link_options(wincpp-settings PRIVATE /DELAYLOAD:wlanapi.dll)
# radios.cpp uses Windows' WinRT interfaces through the C++/WinRT headers of the Windows SDK
target_link_libraries(wincpp-settings PRIVATE WindowsApp)
# Security Center and TPM are missing on some Windows Server installs: loaded on first use, after a check
target_link_libraries(wincpp-settings PRIVATE wscapi tbs wevtapi wuguid oleaut32)
target_link_options(wincpp-settings PRIVATE /DELAYLOAD:wscapi.dll /DELAYLOAD:tbs.dll)
