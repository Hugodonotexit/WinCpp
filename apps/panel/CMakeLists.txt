add_library(wincpp-panel-core STATIC panelcore.cpp)
wincpp_target_defaults(wincpp-panel-core)
target_include_directories(wincpp-panel-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

# The switches themselves are the Settings program's: its Wi-Fi, radio and sound modules are built in here as they are.
wincpp_add_exe(wincpp-panel WIN32 main.cpp bright.cpp events.cpp ../settings/wifi.cpp ../settings/radios.cpp ../settings/audio.cpp)
target_include_directories(wincpp-panel PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../settings")
target_link_libraries(wincpp-panel PRIVATE wincpp-panel-core wincpp-settings-core wincpp-ui user32 gdi32 shell32 ole32 oleaut32 dxva2 wbemuuid)
# wlanapi.dll is missing on Windows Server without the wireless feature: loaded on first use, after a check
target_link_libraries(wincpp-panel PRIVATE wlanapi delayimp)
target_link_options(wincpp-panel PRIVATE /DELAYLOAD:wlanapi.dll)
target_link_libraries(wincpp-panel PRIVATE WindowsApp)
