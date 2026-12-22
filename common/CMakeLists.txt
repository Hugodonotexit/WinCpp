# wincpp-common: what every program and the installer share. Look here before writing a helper.
set(WINCPP_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/gen")
set(WINCPP_TEXTS_H "${WINCPP_GEN_DIR}/wincpp/texts.gen.h")
file(GLOB WINCPP_LANG_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/lang/*.txt")
set(WINCPP_GEN_TEXTS "${PROJECT_SOURCE_DIR}/scripts/gen-texts.ps1")

add_custom_command(
    OUTPUT "${WINCPP_TEXTS_H}"
    COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File "${WINCPP_GEN_TEXTS}"
            -LangDir "${CMAKE_CURRENT_SOURCE_DIR}/lang" -Out "${WINCPP_TEXTS_H}"
    DEPENDS ${WINCPP_LANG_FILES} "${WINCPP_GEN_TEXTS}"
    COMMENT "Generating texts.gen.h from common/lang"
    VERBATIM)

add_library(wincpp-common STATIC
    src/barwidgets.cpp
    src/config.cpp
    src/content.cpp
    src/doctext.cpp
    src/defender.cpp
    src/files.cpp
    src/fingerprint.cpp
    src/index.cpp
    src/journal.cpp
    src/mft.cpp
    src/mft_scan.cpp
    src/pipe.cpp
    src/processes.cpp
    src/registry.cpp
    src/services.cpp
    src/tasks.cpp
    src/text.cpp
    src/textblock.cpp
    src/together.cpp
    src/livewall.cpp
    src/treemap.cpp
    src/utf16.cpp
    "${WINCPP_TEXTS_H}")
wincpp_target_defaults(wincpp-common)
target_include_directories(wincpp-common PUBLIC include "${WINCPP_GEN_DIR}")
target_link_libraries(wincpp-common PUBLIC WIL::WIL PRIVATE advapi32 user32 shell32 ole32 oleaut32 taskschd wbemuuid secur32)
