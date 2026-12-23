# The install logic is a library of its own so that the tests can run it against a temporary folder.
add_library(wincpp-installer-core STATIC install.cpp choice.cpp restore_point.cpp payload.cpp)
wincpp_target_defaults(wincpp-installer-core)
target_include_directories(wincpp-installer-core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-installer-core PUBLIC wincpp-common PRIVATE ole32 advapi32 shell32 shlwapi uuid)

wincpp_add_exe(wincpp-installer main.cpp)
target_link_libraries(wincpp-installer PRIVATE wincpp-installer-core)

# Updates: the signed manifest, the swap of running exes, and the download. The address and the public key are given
# to the build; without them the programs say that this build does not update itself.
set(WINCPP_UPDATE_URL "" CACHE STRING "https address of the folder with manifest.txt, manifest.sig and the exes of the newest release")
set(WINCPP_UPDATE_KEY "" CACHE STRING "the owner's ed25519 public key, hex, as wincpp-sign keygen prints it")
find_package(unofficial-sodium CONFIG REQUIRED)
add_library(wincpp-update STATIC update.cpp)
wincpp_target_defaults(wincpp-update)
target_include_directories(wincpp-update PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(wincpp-update PRIVATE "WINCPP_UPDATE_URL=\"${WINCPP_UPDATE_URL}\"" "WINCPP_UPDATE_KEY=\"${WINCPP_UPDATE_KEY}\"" "WINCPP_VERSION_TEXT=\"v${PROJECT_VERSION}\"")
target_link_libraries(wincpp-update PUBLIC wincpp-common PRIVATE unofficial-sodium::sodium winhttp)
target_link_libraries(wincpp-installer PRIVATE wincpp-update)

wincpp_add_exe(wincpp-sign ../tools/sign/main.cpp)
target_link_libraries(wincpp-sign PRIVATE wincpp-update)
