# wincpp-setup: the installer with every program inside it, one file to hand out. Added last: it carries the
# other targets' exes. The sanitizer and analysis builds leave it out; they would only pack bigger copies.
set(WINCPP_PAYLOAD du diskmap purge debloat photo calc notepad regedit events files devices notify player disks taskmgr
    settings search launcher panel clip snip snap switch volume openwith installer taskbar desktop dock shell)
set(rc_lines "")
set(table_lines "")
set(payload_files "")
set(payload_targets "")
set(id 100)
foreach(name ${WINCPP_PAYLOAD})
    set(file "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/wincpp-${name}.exe")
    string(APPEND rc_lines "${id} RCDATA \"${file}\"\n")
    string(APPEND table_lines "    {L\"wincpp-${name}.exe\", ${id}},\n")
    list(APPEND payload_files "${file}")
    list(APPEND payload_targets wincpp-${name})
    math(EXPR id "${id} + 1")
endforeach()
set(rc "${CMAKE_CURRENT_BINARY_DIR}/payload.rc")
file(CONFIGURE OUTPUT "${rc}" CONTENT "${rc_lines}")
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/payload.gen.h" CONTENT
    "// Written by setup/CMakeLists.txt: the programs wincpp-setup carries, by resource number.\ninline constexpr wincpp::installer::Embedded kPayload[] = {\n${table_lines}};\n")
set_source_files_properties("${rc}" PROPERTIES OBJECT_DEPENDS "${payload_files}")

wincpp_add_exe(wincpp-setup ../installer/main.cpp "${rc}")
set_property(TARGET wincpp-setup PROPERTY RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/setup") # not among the exes it carries
target_compile_definitions(wincpp-setup PRIVATE WINCPP_SETUP)
target_include_directories(wincpp-setup PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(wincpp-setup PRIVATE wincpp-installer-core wincpp-update)
add_dependencies(wincpp-setup ${payload_targets})

# WinCpp.exe: the same programs behind a window, the file people download.
wincpp_add_exe(WinCpp WIN32 gui.cpp "${rc}")
set_property(TARGET WinCpp PROPERTY RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/setup")
target_compile_definitions(WinCpp PRIVATE "WINCPP_SETUP_VERSION=\"v${PROJECT_VERSION}\"")
target_include_directories(WinCpp PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(WinCpp PRIVATE wincpp-installer-core wincpp-ui shell32)
add_dependencies(WinCpp ${payload_targets})
