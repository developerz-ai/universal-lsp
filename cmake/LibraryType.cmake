# Debug trees (dev, dev-lite, asan, tsan, trace) link our libraries, the grammars and the
# vendored code as shared libraries; everything else links them statically.
#
# A Debug tree has some 150 test binaries. Linked statically, each held its own copy of the
# engine, the analysis and 70 MB of grammar tables: 24 GB a tree, and one edited engine file
# relinked all of them. Shared, the edit relinks one library and the suites are ready to run.
#
# Static where the binary is the product or is measured: release and release-static ship one
# file, and the perf, bench and fuzz trees must run the code that ships. Static on Windows
# too: a DLL exports only what is annotated, and nothing here is.
#
# A caller's own -DBUILD_SHARED_LIBS wins.
if(NOT DEFINED BUILD_SHARED_LIBS)
    if(CMAKE_BUILD_TYPE STREQUAL "Debug" AND NOT WIN32)
        set(BUILD_SHARED_LIBS ON)
    else()
        set(BUILD_SHARED_LIBS OFF)
    endif()
endif()

if(BUILD_SHARED_LIBS AND WIN32)
    message(FATAL_ERROR "BUILD_SHARED_LIBS=ON: ulsp has no DLLs, one would export nothing. "
        "Fix: configure without it")
endif()

if(BUILD_SHARED_LIBS)
    # A binary is linked again when its own objects change, not when a library it loads does.
    set(CMAKE_LINK_DEPENDS_NO_SHARED ON)

    # A library that uses a symbol of one it does not name fails its own link: a layer
    # cannot reach up. Apple's linker refuses that by default. The sanitizer runtimes are in
    # the executables only, so a sanitized library always has undefined symbols.
    if(NOT APPLE AND ULSP_SANITIZE STREQUAL "OFF")
        add_link_options(
            "$<$<STREQUAL:$<TARGET_PROPERTY:TYPE>,SHARED_LIBRARY>:LINKER:-z,defs>")
    endif()

    # A library calls its own functions directly. ELF lets another library replace them, so
    # each call goes through a table: 30,000 of them in ulsp_analysis, and tests that spend
    # their time there cost 40% more. Nothing here replaces a function of a library.
    # Apple's linker binds them directly by default.
    if(NOT APPLE)
        add_link_options(
            "$<$<STREQUAL:$<TARGET_PROPERTY:TYPE>,SHARED_LIBRARY>:LINKER:-Bsymbolic-functions>")
    endif()
endif()
if(BUILD_SHARED_LIBS)
    message(STATUS "Libraries: shared")
else()
    message(STATUS "Libraries: static")
endif()
