cmake_minimum_required(VERSION 3.25)
project(WinCpp VERSION 0.1.0 LANGUAGES CXX)

option(WINCPP_TESTS "Build the unit tests" ON)
option(WINCPP_ASAN "Build with AddressSanitizer" OFF)
option(WINCPP_ANALYZE "Run the MSVC static analyzer (/analyze)" OFF)
option(WINCPP_FUZZ "Build the libFuzzer targets for the MFT and journal parsers" OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Static CRT: every exe runs on a clean Windows with nothing to install next to it.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
# One folder for all exes: the installer takes the programs it installs from its own folder.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

include(cmake/wincpp.cmake)

find_package(wil CONFIG REQUIRED)

add_subdirectory(common)
add_subdirectory(ui)
add_subdirectory(installer)
add_subdirectory(apps/du)
add_subdirectory(apps/diskmap)
add_subdirectory(apps/purge)
add_subdirectory(apps/debloat)
add_subdirectory(apps/calc)
add_subdirectory(apps/notepad)
add_subdirectory(apps/regedit)
add_subdirectory(apps/events)
add_subdirectory(apps/devices)
add_subdirectory(apps/notify)
add_subdirectory(apps/player)
add_subdirectory(apps/photo)

if(WINCPP_TESTS)
    enable_testing()
    find_package(Catch2 3 CONFIG REQUIRED)
    add_subdirectory(tests)
endif()
if(WINCPP_FUZZ)
    add_subdirectory(tests/fuzz)
endif()
