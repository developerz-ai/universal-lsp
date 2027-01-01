# The shipped binary: one baseline per architecture, debug info for the separate
# symbols artifact, and a link that needs nothing from the box it lands on.
# Switched on by the `release-static` preset only (docs/engine/releasing.md).
#
# Included before any target exists, so the flags reach vendored code too: a
# single TU built for a newer CPU than the baseline is an illegal instruction on
# someone else's machine, not a build error here.
option(ULSP_RELEASE_STATIC "Baseline -march, debug info and a static link: the release binary" OFF)

# What the compiler is told of how the program runs: which branches are taken, which functions are
# hot (docs/engine/releasing.md#the-profile). `generate` builds the binary that counts, `use` the one
# that ships. A function that changed since the counts were taken is compiled as if there were none, so
# an old profile makes nothing wrong, only less fast. scripts/release/profile-fit.ts says how old it is.
set(ULSP_PROFILE "use" CACHE STRING "The profile of the release binary: use, generate or off")
set_property(CACHE ULSP_PROFILE PROPERTY STRINGS use generate off)
# The systems that have one. Take out a system whose compiler ships no profile runtime: its binary is
# then built without, and nothing else has to know (scripts/release/native-build.ts reads this line).
set(ULSP_PROFILED_SYSTEMS linux darwin windows)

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
    if(NOT ULSP_PROFILE MATCHES "^(use|generate|off)$")
        message(FATAL_ERROR "ULSP_PROFILE is '${ULSP_PROFILE}': say use, generate or off.")
    elseif(ULSP_PROFILE STREQUAL "off" OR NOT _ulsp_system IN_LIST ULSP_PROFILED_SYSTEMS)
        message(STATUS "Release profile: none")
    elseif(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang$")
        message(FATAL_ERROR "ULSP_PROFILE is '${ULSP_PROFILE}', for clang alone, and the compiler is "
                            "${CMAKE_CXX_COMPILER_ID}. Fix: CC=clang CXX=clang++, or -DULSP_PROFILE=off.")
    elseif(ULSP_PROFILE STREQUAL "generate")
        # Atomic: files are read on every core, and a count that is lost is another binary.
        add_compile_options(-fprofile-generate -fprofile-update=atomic)
        add_link_options(-fprofile-generate)
        # The functions are counted before the link would look at them, which only takes its time.
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION OFF)
        message(STATUS "Release profile: this binary writes one")
    else()
        set(_ulsp_profile "${CMAKE_CURRENT_LIST_DIR}/profiles/${_ulsp_system}.tar.zst")
        if(NOT EXISTS "${_ulsp_profile}")
            message(FATAL_ERROR "There is no ${_ulsp_profile}. Fix: bin/dev profile-release makes it "
                                "(docs/engine/releasing.md#the-profile); -DULSP_PROFILE=off goes without.")
        endif()
        # In a directory by its content: another profile is another option, and compiles all anew.
        file(SHA256 "${_ulsp_profile}" _ulsp_profile_sum)
        string(SUBSTRING "${_ulsp_profile_sum}" 0 12 _ulsp_profile_sum)
        set(_ulsp_profile_dir "${CMAKE_BINARY_DIR}/profile-${_ulsp_profile_sum}")
        file(ARCHIVE_EXTRACT INPUT "${_ulsp_profile}" DESTINATION "${_ulsp_profile_dir}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_ulsp_profile}")
        # What never ran is in the profile with counts of zero, and is made small. And nothing is said of
        # a function that changed since: profile-fit.ts counts them better. Clang has no warning of its own
        # for that. LLVM's goes through -Wbackend-plugin, the group for whatever a pass has to say, which
        # stays an error; so it is LLVM that is told. Both options are LLVM's own and not clang's: 18 did
        # not have the first, and no later one has to keep them. So they are asked for here, and a
        # compiler that refuses one stops the build: without it the binary is another one.
        set(_ulsp_probe "${CMAKE_BINARY_DIR}/knows-cold.cpp")
        file(WRITE "${_ulsp_probe}" "int main() { return 0; }\n")
        execute_process(
            COMMAND "${CMAKE_CXX_COMPILER}" -mllvm -pgo-cold-func-opt=optsize
                    -mllvm -no-pgo-warn-mismatch -c "${_ulsp_probe}" -o "${_ulsp_probe}.o"
            RESULT_VARIABLE _ulsp_refused OUTPUT_QUIET ERROR_VARIABLE _ulsp_why)
        if(NOT _ulsp_refused EQUAL 0)
            message(FATAL_ERROR "${CMAKE_CXX_COMPILER} does not take an option for the profile that the "
                                "release is built with (${_ulsp_refused}): ${_ulsp_why}"
                                "Fix: a clang of LLVM 19 or later, or -DULSP_PROFILE=off.")
        endif()
        add_compile_options("-fprofile-use=${_ulsp_profile_dir}/${_ulsp_system}.profdata"
                            "SHELL:-mllvm -pgo-cold-func-opt=optsize"
                            "SHELL:-mllvm -no-pgo-warn-mismatch")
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
