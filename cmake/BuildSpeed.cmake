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
ulsp_forget_missing_program(ULSP_CCACHE)
find_program(ULSP_CCACHE ccache)
if(ULSP_CCACHE)
    set(ulsp_ccache_launcher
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

# Clang PCH files retain absolute paths even with -ffile-prefix-map. Give only the
# PCH an input tied to its build tree so ccache cannot substitute another tree's
# AST. The declaration affects both the direct and preprocessed cache keys.
function(ulsp_use_cached_pch target)
    get_target_property(launcher ${target} CXX_COMPILER_LAUNCHER)
    if(NOT ULSP_CCACHE OR NOT "${launcher}" STREQUAL "${ulsp_ccache_launcher}"
        OR NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang$")
        return()
    endif()
    string(SHA256 pch_identity "${CMAKE_BINARY_DIR}")
    set(header "${CMAKE_CURRENT_BINARY_DIR}/ulsp-pch-cache-identity.hpp")
    file(CONFIGURE OUTPUT "${header}" CONTENT [=[
static_assert(true, "ulsp PCH build tree @pch_identity@");
]=] @ONLY)
    target_precompile_headers(${target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${header}>")
endfunction()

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

# Links are the memory peak of a build. One per 4 GB of RAM keeps a small box out
# of the OOM killer when ninja reaches twenty test binaries at once.
if(NOT CMAKE_JOB_POOL_LINK)
    cmake_host_system_information(RESULT ulsp_ram_mb QUERY TOTAL_PHYSICAL_MEMORY)
    math(EXPR ulsp_link_jobs "${ulsp_ram_mb} / 4096")
    if(ulsp_link_jobs LESS 1)
        set(ulsp_link_jobs 1)
    endif()
    set_property(GLOBAL APPEND PROPERTY JOB_POOLS "ulsp_link=${ulsp_link_jobs}")
    set(CMAKE_JOB_POOL_LINK ulsp_link)
    message(STATUS "Parallel links: ${ulsp_link_jobs}")
endif()
