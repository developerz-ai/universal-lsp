# Third-party code — pinned in third_party/manifest.json, fetched at CONFIGURE
# time through CPM.cmake into the shared CPM_SOURCE_CACHE, compiled in. Nothing is
# committed and nothing is fetched at runtime: the shipped binary is static and
# never touches the network (docs/spec.md, "no external processes"; ADR 0011).
#
# One CPMAddPackage per manifest row, DOWNLOAD_ONLY: upstream build systems never
# run — cmake/deps/*.cmake and cmake/Grammars.cmake define the targets from
# `<name>_SOURCE_DIR`. Each archive is verified against the row's sha256 and lands
# in ${CPM_SOURCE_CACHE}/<name>/<sha256>, so a re-pin is a new directory
# and every build tree shares one download.
#
# Offline: -DULSP_DEPS_OFFLINE=ON (or FETCHCONTENT_FULLY_DISCONNECTED=ON) builds
# from the cache only and fails naming the missing dependency. A local checkout of one
# dependency: -DCPM_<name>_SOURCE=<dir> (CPM's override).
#
# Warnings are OFF for third-party targets only, by two mechanisms that never reach
# our own code: SYSTEM include directories (their headers stay quiet inside our
# TUs) and a per-target `-w` on targets that compile only their sources. Our
# targets keep `ulsp_warnings` and -Werror untouched (docs/standards/code-style.md).

option(ULSP_DEPS_OFFLINE "Configure from CPM_SOURCE_CACHE only; never download" OFF)
if(FETCHCONTENT_FULLY_DISCONNECTED)
    set(ULSP_DEPS_OFFLINE ON)
endif()

# FetchContent fetches in this process, not in a CMake project and a build of its own for each of
# the 64 archives: the release's configure takes 38 s and not 51 on Linux, 43 and not 84 on macOS.
# As a default, because CPM.cmake sets its policies itself. CMake before 3.30 has none of it.
set(CMAKE_POLICY_DEFAULT_CMP0168 NEW)
include(GetCPM)

set(ULSP_MANIFEST "${PROJECT_SOURCE_DIR}/third_party/manifest.json")
set_property(DIRECTORY "${PROJECT_SOURCE_DIR}" APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${ULSP_MANIFEST}")
file(READ "${ULSP_MANIFEST}" ULSP_MANIFEST_JSON)

# Marks a target as compiling third-party sources only. Never call this on a
# target that compiles a file we wrote — that would be a new warning suppression.
#
# Debug builds (dev, asan) compile vendored code -O2: we step through our own
# code, not tree-sitter's or Lua's, and at -O0 they dominated the test suite —
# compiling one grammar's queries (ts_query_new) ran ~10x slower, and dozens of
# suites compile every language's. The sanitizers still instrument it, and the
# release presets already optimise it, so this is the code that ships. Line tables
# are enough of it in a stack trace. MSVC is excluded: its /O2 is rejected beside
# Debug's /RTC1.
function(ulsp_third_party_target target)
    get_target_property(_type ${target} TYPE)
    if(NOT _type STREQUAL "INTERFACE_LIBRARY")
        target_compile_options(${target} PRIVATE -w
            "$<$<AND:$<CONFIG:Debug>,$<NOT:$<C_COMPILER_ID:MSVC>>>:-O2;$<IF:$<BOOL:${ULSP_DEBUG_INFO}>,-g1,-g0>>")
    endif()
endfunction()

# ulsp_fetch(<name> <archive> <sha256> <marker> [CPMAddPackage args...])
#
# The one way this build downloads anything. <marker> is a file the extracted
# archive must contain (a manifest row's license) — the completeness check.
# A macro, not a function: CPMAddPackage publishes <name>_SOURCE_DIR into the
# calling scope, and targets read it from directory scope.
macro(ulsp_fetch _name _archive _sha256 _marker)
    string(TOLOWER "${_name}" _lower)
    set(_cached "${CPM_SOURCE_CACHE}/${_lower}/${_sha256}")

    # A failed download or hash mismatch leaves an empty ${_cached} behind, which
    # CPM would reuse forever. Drop it under CPM's own lock so the retry fetches.
    if(EXISTS "${_cached}" AND NOT EXISTS "${_cached}/${_marker}")
        file(LOCK "${_cached}/../cmake.lock")
        if(NOT EXISTS "${_cached}/${_marker}")
            message(STATUS "Dependency '${_name}': discarding incomplete ${_cached}")
            file(REMOVE_RECURSE "${_cached}")
        endif()
        file(LOCK "${_cached}/../cmake.lock" RELEASE)
    endif()

    if(ULSP_DEPS_OFFLINE AND NOT CPM_${_name}_SOURCE AND NOT EXISTS "${_cached}")
        message(FATAL_ERROR "Dependency '${_name}' is not in the cache (${_cached}) and "
            "ULSP_DEPS_OFFLINE=ON forbids downloading ${_archive}. Fix: run `bin/dev deps` "
            "once with network, or point CPM_SOURCE_CACHE at a populated cache.")
    endif()
    if(NOT EXISTS "${_cached}")
        # Named before the fetch: a download or HASH mismatch error that follows is
        # this dependency's, and the fix is in its pinned URL / sha256.
        message(STATUS "Fetching '${_name}' from ${_archive} (sha256 ${_sha256})")
    endif()

    CPMAddPackage(
        NAME ${_name}
        URL ${_archive}
        URL_HASH SHA256=${_sha256}
        CUSTOM_CACHE_KEY ${_sha256}
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
        ${ARGN})

    # Also catches a license path the archive does not have, and a CPM_<name>_SOURCE
    # override pointing somewhere that is not this dependency.
    ulsp_require_license(${_name} "${${_name}_SOURCE_DIR}" "${_marker}")
endmacro()

# Every manifest row is DOWNLOAD_ONLY: its build system never runs. Its license
# text lands in ${ULSP_LICENSES_DIR}/<name>.txt: the binary statically contains
# every row, so the release archive ships every notice.
set(ULSP_LICENSES_DIR "${PROJECT_BINARY_DIR}/licenses")
string(JSON _deps_n LENGTH "${ULSP_MANIFEST_JSON}" dependencies)
math(EXPR _deps_last "${_deps_n} - 1")
foreach(_i RANGE ${_deps_last})
    string(JSON _row GET "${ULSP_MANIFEST_JSON}" dependencies ${_i})
    string(JSON _row_name GET "${_row}" name)
    string(JSON _row_archive GET "${_row}" archive)
    string(JSON _row_sha256 GET "${_row}" sha256)
    string(JSON _row_license_type TYPE "${_row}" license)
    if(_row_license_type STREQUAL "OBJECT")
        string(JSON _row_license GET "${_row}" license extract)
    else()
        string(JSON _row_license GET "${_row}" license)
    endif()
    ulsp_fetch(${_row_name} ${_row_archive} ${_row_sha256} ${_row_license} DOWNLOAD_ONLY YES)

    # The notice that ships beside the binary (scripts/release/package.ts --licenses).
    set(_row_notice "${ULSP_LICENSES_DIR}/${_row_name}.txt")
    if(_row_license_type STREQUAL "OBJECT")
        string(JSON _row_from GET "${_row}" license from)
        string(JSON _row_to GET "${_row}" license to)
        ulsp_extract_license(${_row_name} "${${_row_name}_SOURCE_DIR}/${_row_license}"
            "${_row_from}" "${_row_to}" "${_row_notice}")
    else()
        configure_file("${${_row_name}_SOURCE_DIR}/${_row_license}" "${_row_notice}" COPYONLY)
    endif()
endforeach()

find_package(Threads REQUIRED)

include(deps/tree-sitter)
include(deps/xxhash)
include(deps/yyjson)
include(deps/unordered-dense)
include(deps/lua)
include(deps/asio)
include(deps/mimalloc)
include(deps/mbedtls)
include(deps/monocypher)
include(deps/tinf)
include(deps/sqlite)
include(deps/zstd)
include(Grammars)
