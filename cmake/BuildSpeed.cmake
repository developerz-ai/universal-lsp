# Faster rebuilds and links from tools the box already has. Everything here is
# PROBED and used when found, never required: a box without them builds the same
# targets, slower. `bin/dev doctor` reports what this box ended up with.
include(CheckCXXCompilerFlag)
include(CheckLinkerFlag)

# Object bytes must not embed the checkout's absolute path, or a cache entry made
# in one worktree is wrong in the next (debug info, __FILE__). With the map every
# path is recorded relative to the repo root — run gdb from there.
check_cxx_compiler_flag("-ffile-prefix-map=/a=." ULSP_HAS_FILE_PREFIX_MAP)
if(ULSP_HAS_FILE_PREFIX_MAP)
    add_compile_options("-ffile-prefix-map=${PROJECT_SOURCE_DIR}=.")
endif()

# A cached probe outlives the tool it found: uninstall ccache or mold and the next
# configure would keep launching a path that is gone. Forget a result whose
# program no longer exists, and whatever was derived from it, so it is probed again.
function(ulsp_forget_missing_program var)
    if(${var} AND NOT EXISTS "${${var}}")
        unset(${var} CACHE)
        foreach(derived IN LISTS ARGN)
            unset(${derived} CACHE)
        endforeach()
    endif()
endfunction()

# ccache, as the compiler launcher. A launcher the caller already chose (a cache
# variable, or the CMAKE_<LANG>_COMPILER_LAUNCHER environment variable) wins —
# and so does one set to nothing, which is how a caller asks for no launcher.
#
# The settings ride on the launcher, not on the box's ccache.conf, so every
# worktree and checkout of this repo shares hits with zero setup:
#   BASEDIR + NOHASHDIR  paths under the repo are hashed relative, cwd is not hashed
#   SLOPPINESS           only what ccache needs to cache a precompiled header. The
#                        include_file_mtime/ctime checks stay ON: they are what stops
#                        a header saved mid-compile from caching the old object under
#                        the new header's hash, and an agent saving mid-build is normal
#   DEPEND               a miss skips the extra preprocessor run (ninja passes -MD)
#   ccache-size.sh       20 GB where nobody chose a size. ccache's own 5 GiB is less than two
#                        branches' trees, and every compile trims the cache to the size it
#                        is told: one build started without this evicts what the others
#                        stored (13 340 cleanups and 44% hits before it was here). Not on
#                        Windows, which has no sh to run it
ulsp_forget_missing_program(ULSP_CCACHE)
find_program(ULSP_CCACHE ccache)
if(ULSP_CCACHE)
    execute_process(COMMAND "${ULSP_CCACHE}" --show-config
        OUTPUT_VARIABLE ulsp_ccache_config ERROR_QUIET)
    set(ulsp_ccache_size "")
    if(NOT WIN32 AND ulsp_ccache_config MATCHES "\\(default\\) max_size = ")
        set(ulsp_ccache_size "${CMAKE_CURRENT_LIST_DIR}/ccache-size.sh" "${ULSP_CCACHE}"
            "$ENV{CCACHE_DIR}:$ENV{CCACHE_CONFIGPATH}:$ENV{XDG_CONFIG_HOME}:$ENV{HOME}")
    endif()
    set(ulsp_ccache_launcher
        ${ulsp_ccache_size}
        "${CMAKE_COMMAND}" -E env
        "CCACHE_BASEDIR=${PROJECT_SOURCE_DIR}"
        CCACHE_NOHASHDIR=true
        CCACHE_SLOPPINESS=pch_defines,time_macros
        CCACHE_COMPRESS=true
        CCACHE_DEPEND=true
        "${ULSP_CCACHE}")
    foreach(lang C CXX)
        if(NOT DEFINED CMAKE_${lang}_COMPILER_LAUNCHER)
            set(CMAKE_${lang}_COMPILER_LAUNCHER ${ulsp_ccache_launcher})
        endif()
    endforeach()
    message(STATUS "Compiler launcher: ${ULSP_CCACHE} (shared across checkouts)")
endif()

# Makes the precompiled header `target` builds safe to cache. Clang writes into it
#   the mtimes of its headers       a hit must survive a checkout's own timestamps,
#                                   so they are left out
#   its source's absolute path      and refuses the file once that path is gone: a hit
#                                   from a build tree since removed failed every build.
#                                   The tree is part of the key, so none is shared
# GCC writes neither.
function(ulsp_cacheable_pch target)
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang$" AND NOT MSVC)
        string(MD5 tree "${PROJECT_BINARY_DIR}")
        target_compile_options(${target} PRIVATE
            "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-Xclang -fno-pch-timestamp>"
            # Clang takes the flag and does nothing with it; ccache hashes it.
            "$<$<COMPILE_LANGUAGE:CXX>:-frandom-seed=${tree}>")
    endif()
endfunction()

# Parses the headers most of `target`'s files include once, in the trees people build in all
# day. Two thirds of a compile was headers, most of it ours: the PCH takes 25-43% off a file.
# List a header only when most files include it: an edit to it rebuilds the whole target.
# Debug only (ULSP_PRECOMPILE): the release build and clang-tidy (scripts/lib/tidy-db.ts) read
# every file without it, so a file that forgot an include still fails.
#
# Not on Windows: clang forgets, in a precompiled header, that a thrown exception has a copy
# constructor (scripts/pch-exceptions.test.ts). std::exception_ptr then copies its bytes, and
# an error carried from a worker thread to its caller is freed twice.
if(CMAKE_BUILD_TYPE STREQUAL "Debug" AND NOT WIN32)
    set(ULSP_PRECOMPILE ON)
else()
    set(ULSP_PRECOMPILE OFF)
endif()
function(ulsp_precompile target)
    if(NOT ULSP_PRECOMPILE)
        return()
    endif()
    set(headers "")
    foreach(header IN LISTS ARGN)
        list(APPEND headers "$<$<COMPILE_LANGUAGE:CXX>:<${header}$<ANGLE-R>>")
    endforeach()
    target_precompile_headers(${target} PRIVATE ${headers})
    ulsp_cacheable_pch(${target})
endfunction()

# Debug info of a Debug build stays beside its object (`x.cpp.dwo`) and out of the link.
# Every test binary links the whole engine, so each of 200 carried its own copy of it:
# 18 GB of a 20 GB dev tree, most of the link time and two thirds of its memory. gdb finds
# the .dwo files by themselves, from the repo root. ELF only; a sanitized build keeps line
# tables alone, inside (CMakePresets.json), because its reports read them from the binary.
if(UNIX AND NOT APPLE AND ULSP_SANITIZE STREQUAL "OFF")
    check_cxx_compiler_flag("-gsplit-dwarf" ULSP_HAS_SPLIT_DWARF)
    if(ULSP_HAS_SPLIT_DWARF)
        add_compile_options("$<$<CONFIG:Debug>:-gsplit-dwarf>")
    endif()
endif()

# mold, else lld, else the toolchain's default linker. Finding the program is not
# enough — the compiler driver has to accept `-fuse-ld=<name>` (gcc < 12.1 rejects
# mold) — so the flag is link-checked before it is used. CMAKE_LINKER_TYPE would
# say this in one line, but it needs CMake 3.29 and the floor here is 3.24.
#
# A caller who already chose a linker keeps it: link options land after
# CMAKE_*_LINKER_FLAGS on the command line and the last -fuse-ld wins, so adding
# one here would overrule `-DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=bfd` or LDFLAGS. The
# per-configuration variables (`…_LINKER_FLAGS_DEBUG`) count the same.
# ULSP_LINKER records the answer for `bin/dev doctor`.
set(ULSP_LINKER "default" CACHE INTERNAL "Linker cmake/BuildSpeed.cmake settled on")
set(ulsp_linker_candidates mold lld)
get_cmake_property(ulsp_link_flag_vars VARIABLES)
list(FILTER ulsp_link_flag_vars INCLUDE REGEX "^CMAKE_(EXE|SHARED|MODULE)_LINKER_FLAGS(_.+)?$")
set(ulsp_caller_link_flags "")
foreach(var IN LISTS ulsp_link_flag_vars)
    string(APPEND ulsp_caller_link_flags " ${${var}}")
endforeach()
if(DEFINED CMAKE_LINKER_TYPE OR ulsp_caller_link_flags MATCHES "-fuse-ld=")
    set(ulsp_linker_candidates "")
    set(ULSP_LINKER "caller" CACHE INTERNAL "")
    message(STATUS "Linker: the caller's choice")
endif()
foreach(linker IN LISTS ulsp_linker_candidates)
    ulsp_forget_missing_program(ULSP_LINKER_${linker} ULSP_HAS_FUSE_LD_${linker})
    find_program(ULSP_LINKER_${linker} NAMES ${linker} ld.${linker})
    if(ULSP_LINKER_${linker})
        check_linker_flag(CXX "-fuse-ld=${linker}" ULSP_HAS_FUSE_LD_${linker})
        if(ULSP_HAS_FUSE_LD_${linker})
            add_link_options("-fuse-ld=${linker}")
            set(ULSP_LINKER "${linker}" CACHE INTERNAL "")
            message(STATUS "Linker: ${linker}")
            break()
        endif()
    endif()
endforeach()

# Links are the memory peak of a build. One per 2 GB of RAM keeps a small box out
# of the OOM killer when ninja reaches twenty test binaries at once: the largest takes
# 0.6 GB with mold (measured on analysis_resolve_test, 0.8 GB with its debug info). CMake sees the
# machine's RAM, not a container's cap: bin/dev and bin/check pass the memory they
# measured (scripts/lib/mem-budget.ts) in ULSP_MEMORY_BUDGET_MIB.
if(NOT CMAKE_JOB_POOL_LINK)
    set(ulsp_ram_mb "$ENV{ULSP_MEMORY_BUDGET_MIB}")
    if(ulsp_ram_mb STREQUAL "")
        cmake_host_system_information(RESULT ulsp_ram_mb QUERY TOTAL_PHYSICAL_MEMORY)
    elseif(NOT ulsp_ram_mb MATCHES "^[1-9][0-9]*$")
        message(FATAL_ERROR
            "ULSP_MEMORY_BUDGET_MIB is '${ulsp_ram_mb}'; it must be a whole number of MiB.")
    endif()
    math(EXPR ulsp_link_jobs "${ulsp_ram_mb} / 2048")
    if(ulsp_link_jobs LESS 1)
        set(ulsp_link_jobs 1)
    endif()
    set_property(GLOBAL APPEND PROPERTY JOB_POOLS "ulsp_link=${ulsp_link_jobs}")
    set(CMAKE_JOB_POOL_LINK ulsp_link)
    message(STATUS "Parallel links: ${ulsp_link_jobs}")
endif()
