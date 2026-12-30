# The shipped binary: one baseline per architecture, debug info for the separate
# symbols artifact, and a link that needs nothing from the box it lands on.
# Switched on by the `release-static` preset only (docs/engine/releasing.md).
#
# Included before any target exists, so the flags reach vendored code too: a
# single TU built for a newer CPU than the baseline is an illegal instruction on
# someone else's machine, not a build error here.
option(ULSP_RELEASE_STATIC "Baseline -march, debug info and a static link: the release binary" OFF)

# What the compiler is told of how the program runs: which branches are taken, which functions are
# hot (docs/engine/releasing.md#the-profile). A function that changed since the profile was taken is
# compiled as if there were none: an old profile makes nothing wrong, only less fast.
set(ULSP_PROFILE "use" CACHE STRING "The profile of the release binary: use, generate or off")
set_property(CACHE ULSP_PROFILE PROPERTY STRINGS use generate off)

if(ULSP_RELEASE_STATIC)
    string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" _ulsp_arch)
    if(CMAKE_OSX_ARCHITECTURES)
        string(TOLOWER "${CMAKE_OSX_ARCHITECTURES}" _ulsp_arch)
    endif()

    if(_ulsp_arch MATCHES "^(x86_64|amd64)$")
        set(_ulsp_march x86-64-v2)
    elseif(_ulsp_arch MATCHES "^(aarch64|arm64)$")
        set(_ulsp_march armv8-a)
    else()
        message(FATAL_ERROR
            "ULSP_RELEASE_STATIC: no release baseline for processor '${_ulsp_arch}'. "
            "Releases ship x86_64 (x86-64-v2) and arm64 (armv8-a); add the baseline in "
            "cmake/ReleaseStatic.cmake before releasing another architecture.")
    endif()

    # Full optimisation, and symbols to split out of the binary after the link (stripped binary +
    # separate debug file). They are for a crash file's addresses (scripts/symbolize.ts): the
    # functions, inlined ones too, and their lines. Variables would double the file and take an
    # eighth of the build.
    add_compile_options(-march=${_ulsp_march} -gline-tables-only)
    add_link_options(-g)

    string(TOLOWER "${CMAKE_SYSTEM_NAME}" _ulsp_system)
    set(_ulsp_profile "${CMAKE_CURRENT_LIST_DIR}/profiles/${_ulsp_system}.tar.xz")
    if(NOT ULSP_PROFILE MATCHES "^(use|generate|off)$")
        message(FATAL_ERROR "ULSP_PROFILE is '${ULSP_PROFILE}': say use, generate or off.")
    elseif(ULSP_PROFILE STREQUAL "generate")
        # Atomic: files are read on every core, and a count that is lost is another binary.
        add_compile_options(-fprofile-generate -fprofile-update=atomic)
        add_link_options(-fprofile-generate)
    elseif(ULSP_PROFILE STREQUAL "use" AND EXISTS "${_ulsp_profile}")
        file(ARCHIVE_EXTRACT INPUT "${_ulsp_profile}" DESTINATION "${CMAKE_BINARY_DIR}/profile")
        add_compile_options("-fprofile-use=${CMAKE_BINARY_DIR}/profile/${_ulsp_system}.profdata"
                            -Wno-profile-instr-out-of-date -Wno-profile-instr-unprofiled
                            -Wno-backend-plugin)
        message(STATUS "Release profile: ${_ulsp_profile}")
    endif()

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # Fully static. The release build links musl (docker/release.Dockerfile), so
        # the binary runs on any distro and in a `scratch` container.
        add_link_options(-static)
        # musl gives a thread what the binary asks for here, and 128 KiB where it asks for nothing:
        # less than a walk of nested code may take (analysis/src/types/walk_limits.hpp). As much as
        # Windows gives, on which the tests of deep input run. scripts/release/package.ts looks.
        add_link_options("LINKER:-z,stack-size=1048576")
        # What ties a crash file to ulsp.debug (scripts/symbolize.ts). Not every
        # clang asks its linker for one.
        add_link_options("LINKER:--build-id=sha1")
    elseif(WIN32)
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")
        # The objects the link-time optimisation makes stay here, for the look into them that
        # follows (scripts/lib/windows-throws.ts): what the compiler left is bitcode.
        add_link_options("LINKER:/lldltocache:${CMAKE_BINARY_DIR}/lto")
    endif()
    # macOS has no static libSystem: the binary links the system libraries every
    # Mac ships, and nothing else.
    if(APPLE)
        # LTO generates the code at link time, into temporary objects ld deletes
        # with their debug map: dsymutil then finds no symbols and the .dSYM
        # ships empty. Keep them, one directory per binary.
        add_link_options("LINKER:-object_path_lto,${CMAKE_BINARY_DIR}/lto/$<TARGET_PROPERTY:NAME>")
    endif()

    message(STATUS "Release static: -march=${_ulsp_march}")
endif()

# Of the sources of `target`, those that write an answer, install or update are compiled for size
# in the shipped binary: they run for microseconds once a question, and ADR 0011 caps the binary.
# What reads code and resolves it stays at full optimisation.
function(ulsp_small_where_cold target)
    if(ULSP_RELEASE_STATIC AND NOT MSVC)
        get_target_property(_sources ${target} SOURCES)
        list(FILTER _sources INCLUDE REGEX
             "^src/(cli|daemon|edit|install|lsp|mcp|render|report|update)/")
        set_property(SOURCE ${_sources} APPEND PROPERTY COMPILE_OPTIONS -Os)
        # The target's precompiled header is of full optimisation, and clang refuses it here.
        set_property(SOURCE ${_sources} PROPERTY SKIP_PRECOMPILE_HEADERS ON)
    endif()
endfunction()
