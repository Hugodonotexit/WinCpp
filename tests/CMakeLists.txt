add_executable(wincpp-tests
    test_calc.cpp
    test_config.cpp
    test_debloat.cpp
    test_install.cpp
    test_launcher.cpp
    test_mods.cpp
    test_journal.cpp
    test_mft.cpp
    test_notepad.cpp
    test_photo.cpp
    test_purge.cpp
    test_disks.cpp
    test_doctext.cpp
    test_update.cpp
    test_taskbar.cpp
    test_desktop.cpp
    test_together.cpp
    test_livewall.cpp
    test_fingerprint.cpp
    test_barwidgets.cpp
    test_files.cpp
    test_notify.cpp
    test_panel.cpp
    test_clip.cpp
    test_snip.cpp
    test_snap.cpp
    test_switch.cpp
    test_volume.cpp
    test_openwith.cpp
    test_player.cpp
    test_regedit.cpp
    test_search.cpp
    test_taskmgr.cpp
    test_taskmgr_tables.cpp
    test_taskmgr_perf.cpp
    test_taskmgr_usage.cpp
    test_taskmgr_rules.cpp
    test_taskmgr_hints.cpp
    test_taskmgr_suspect.cpp
    test_taskmgr_boost.cpp
    test_settings.cpp
    test_tools.cpp
    test_system.cpp
    test_text.cpp
    test_ui.cpp
    test_zip.cpp)
wincpp_target_defaults(wincpp-tests)
target_link_libraries(wincpp-tests PRIVATE wincpp-common wincpp-installer-core wincpp-update wincpp-taskbar-core wincpp-taskbar-inputs wincpp-desktop-core wincpp-purge-rules wincpp-debloat-rules wincpp-photo-image wincpp-calc-core wincpp-notepad-core wincpp-regedit-core wincpp-events-core wincpp-files-core wincpp-files-bin wincpp-files-zip wincpp-devices-rules wincpp-notify-core wincpp-panel-core wincpp-clip-core wincpp-snip-core wincpp-snap-core wincpp-switch-core wincpp-volume-core wincpp-openwith-core wincpp-player-core wincpp-disks-rules wincpp-taskmgr-core wincpp-settings-core wincpp-launcher-core wincpp-launcher-mods wincpp-search-files wincpp-ui Catch2::Catch2WithMain)

find_package(ZLIB REQUIRED) # the ZIP tests unpack what the writer packed
target_link_libraries(wincpp-tests PRIVATE ZLIB::ZLIB)

include(Catch)
catch_discover_tests(wincpp-tests)
target_compile_definitions(wincpp-tests PRIVATE "WINCPP_TEST_UPDATE_URL=\"${WINCPP_UPDATE_URL}\"" "WINCPP_TEST_UPDATE_KEY=\"${WINCPP_UPDATE_KEY}\"")
