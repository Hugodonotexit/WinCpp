add_executable(wincpp-tests
    test_config.cpp
    test_install.cpp
    test_journal.cpp
    test_mft.cpp
    test_system.cpp
    test_text.cpp)
wincpp_target_defaults(wincpp-tests)
target_link_libraries(wincpp-tests PRIVATE wincpp-common wincpp-installer-core Catch2::Catch2WithMain)

include(Catch)
catch_discover_tests(wincpp-tests)
