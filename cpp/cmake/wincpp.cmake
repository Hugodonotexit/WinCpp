# Compiler settings every WinCpp target shares.
function(wincpp_target_defaults tgt)
    target_compile_definitions(${tgt} PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
    if(MSVC)
        target_compile_options(${tgt} PRIVATE /W4 /WX /permissive- /utf-8 /EHsc)
        if(WINCPP_ANALYZE)
            target_compile_options(${tgt} PRIVATE /analyze /analyze:external-)
        endif()
        if(WINCPP_ASAN OR WINCPP_FUZZ)
            target_compile_options(${tgt} PRIVATE /fsanitize=address)
            # The vcpkg libraries (Catch2) are built without ASan, and the linker refuses to mix annotated and
            # plain std::vector / std::string. shortcut: no container-overflow checks; heap, stack and
            # use-after-free checks stay. Build the dependencies with ASan (a custom triplet) to get them back.
            target_compile_definitions(${tgt} PRIVATE _DISABLE_VECTOR_ANNOTATION _DISABLE_STRING_ANNOTATION)
        endif()
    endif()
endfunction()

# An exe: the shared settings, the common library and the manifest (DPI awareness, long paths).
function(wincpp_add_exe tgt)
    add_executable(${tgt} ${ARGN} "${PROJECT_SOURCE_DIR}/common/res/app.manifest")
    wincpp_target_defaults(${tgt})
    target_link_libraries(${tgt} PRIVATE wincpp-common)
endfunction()
