# libFuzzer targets (MSVC: /fsanitize=fuzzer, which needs AddressSanitizer too). Build with the "fuzz" preset, then e.g.
#   build\fuzz\bin\fuzz-mft.exe -max_total_time=60
foreach(name mft journal index)
    add_executable(fuzz-${name} fuzz_${name}.cpp)
    wincpp_target_defaults(fuzz-${name})
    target_compile_options(fuzz-${name} PRIVATE /fsanitize=fuzzer)
    target_link_libraries(fuzz-${name} PRIVATE wincpp-common)
endforeach()
# the parsers of mods, histories, pins, desktop places, bar widgets and Boost profiles ride along
target_link_libraries(fuzz-index PRIVATE wincpp-launcher-core wincpp-update wincpp-taskbar-core wincpp-desktop-core wincpp-taskmgr-core wincpp-settings-core)
