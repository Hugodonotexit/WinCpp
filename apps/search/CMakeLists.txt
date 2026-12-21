# Reading files for a search inside them is a library of its own: the search card and the tests use it too.
add_library(wincpp-search-files STATIC infiles.cpp docfilter.cpp)
wincpp_target_defaults(wincpp-search-files)
target_include_directories(wincpp-search-files PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(wincpp-search-files PUBLIC wincpp-common PRIVATE query shlwapi propsys shell32 ole32)

wincpp_add_exe(wincpp-search main.cpp serve.cpp)
target_link_libraries(wincpp-search PRIVATE wincpp-search-files shell32 ole32)
# A question to the servers needs none of these: loaded only by the paths that use them (reading documents, serving),
# so the program that is started for every search starts sooner.
target_link_libraries(wincpp-search PRIVATE delayimp)
target_link_options(wincpp-search PRIVATE /DELAYLOAD:shell32.dll /DELAYLOAD:ole32.dll /DELAYLOAD:query.dll /DELAYLOAD:shlwapi.dll /DELAYLOAD:user32.dll)
