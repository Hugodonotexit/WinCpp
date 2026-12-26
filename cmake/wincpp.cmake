# Compiler settings every WinCpp target shares.
function(wincpp_target_defaults tgt)
    target_compile_definitions(${tgt} PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
    if(MSVC)
        target_compile_options(${tgt} PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)
        if(WINCPP_ANALYZE)
            target_compile_options(${tgt} PRIVATE /analyze /analyze:external-)
        endif()
        if(WINCPP_ASAN OR WINCPP_FUZZ)
            # /bigobj: AddressSanitizer makes more sections than an object file holds by default
            target_compile_options(${tgt} PRIVATE /fsanitize=address /bigobj)
            # The vcpkg libraries (Catch2) are built without ASan, and the linker refuses to mix annotated and
            # plain std::vector / std::string / std::optional. shortcut: no container-overflow checks; heap, stack
            # and use-after-free checks stay. Build the dependencies with ASan (a custom triplet) to get them back.
            # _DISABLE_STL_ANNOTATION covers what newer compilers annotate (optional since MSVC 14.5x); the single
            # ones are for the compilers that do not know it.
            target_compile_definitions(${tgt} PRIVATE _DISABLE_STL_ANNOTATION _DISABLE_VECTOR_ANNOTATION _DISABLE_STRING_ANNOTATION _DISABLE_OPTIONAL_ANNOTATION)
        endif()
    endif()
endfunction()

# An exe: the shared settings, the common library, the manifest (DPI awareness, long paths) and its icon.
# The icon is common/res/icons/<name>.ico for wincpp-<name>, or the installer's when there is none; it is
# resource 1, which Explorer shows for the file and ui::app_icon() loads for the windows.
function(wincpp_add_exe tgt)
    string(REGEX REPLACE "^wincpp-" "" name "${tgt}")
    set(icon "${PROJECT_SOURCE_DIR}/common/res/icons/${name}.ico")
    if(NOT EXISTS "${icon}")
        set(icon "${PROJECT_SOURCE_DIR}/common/res/icons/installer.ico")
    endif()
    set(rc "${CMAKE_CURRENT_BINARY_DIR}/${tgt}-icon.rc")
    file(CONFIGURE OUTPUT "${rc}" CONTENT "1 ICON \"${icon}\"\n")
    add_executable(${tgt} ${ARGN} "${PROJECT_SOURCE_DIR}/common/res/app.manifest" "${rc}")
    set_source_files_properties("${rc}" PROPERTIES OBJECT_DEPENDS "${icon}")
    wincpp_target_defaults(${tgt})
    target_link_libraries(${tgt} PRIVATE wincpp-common)
endfunction()
