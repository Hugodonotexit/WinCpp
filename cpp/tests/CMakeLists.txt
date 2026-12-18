add_executable(wincpp-tests
    test_calc.cpp
    test_config.cpp
    test_debloat.cpp
    test_install.cpp
    test_journal.cpp
    test_mft.cpp
    test_notepad.cpp
    test_photo.cpp
    test_purge.cpp
    test_disks.cpp
    test_notify.cpp
    test_player.cpp
    test_regedit.cpp
    test_taskmgr.cpp
    test_taskmgr_tables.cpp
    test_taskmgr_perf.cpp
    test_taskmgr_usage.cpp
    test_tools.cpp
    test_system.cpp
    test_text.cpp
    test_ui.cpp)
wincpp_target_defaults(wincpp-tests)
target_link_libraries(wincpp-tests PRIVATE wincpp-common wincpp-installer-core wincpp-purge-rules wincpp-debloat-rules wincpp-photo-image wincpp-calc-core wincpp-notepad-core wincpp-regedit-core wincpp-events-core wincpp-devices-rules wincpp-notify-core wincpp-player-core wincpp-disks-rules wincpp-taskmgr-core wincpp-ui Catch2::Catch2WithMain)

include(Catch)
catch_discover_tests(wincpp-tests)
