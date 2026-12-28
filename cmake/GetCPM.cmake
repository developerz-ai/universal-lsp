# CPM.cmake — the dependency layer under cmake/ThirdParty.cmake. MIT. Pinned by
# version AND sha256, like every other third-party input: a moved release asset
# fails the configure instead of changing what the build runs.
#
# CPM_SOURCE_CACHE is where every fetched archive lands, shared by every build
# tree, worktree and CI run on the box. Resolution order: -DCPM_SOURCE_CACHE,
# $CPM_SOURCE_CACHE, $XDG_CACHE_HOME/CPM, ~/.cache/CPM.

include(DepIntegrity)

set(ULSP_CPM_VERSION 0.43.2)
set(ULSP_CPM_SHA256 49a3bef91ceb65bb66d57255e12d1ffd22abc2f6408fa9fe4534c544a2f232aa)

if(NOT CPM_SOURCE_CACHE)
    if(DEFINED ENV{CPM_SOURCE_CACHE})
        set(_cache "$ENV{CPM_SOURCE_CACHE}")
    elseif(DEFINED ENV{XDG_CACHE_HOME})
        set(_cache "$ENV{XDG_CACHE_HOME}/CPM")
    elseif(DEFINED ENV{HOME})
        set(_cache "$ENV{HOME}/.cache/CPM")
    elseif(DEFINED ENV{USERPROFILE})
        set(_cache "$ENV{USERPROFILE}/.cache/CPM")
    else()
        message(FATAL_ERROR "No dependency cache location: set CPM_SOURCE_CACHE "
            "(environment or -DCPM_SOURCE_CACHE=<dir>) to a writable directory.")
    endif()
    file(TO_CMAKE_PATH "${_cache}" _cache)
    # A leading ~ expanded explicitly: CI sets CPM_SOURCE_CACHE=~/.cache/CPM, and a
    # Windows cmd shell has no HOME. Same home directory actions/cache expands to.
    if(_cache MATCHES "^~(/|$)")
        if(WIN32 AND DEFINED ENV{USERPROFILE})
            file(TO_CMAKE_PATH "$ENV{USERPROFILE}" _home)
        elseif(DEFINED ENV{HOME})
            set(_home "$ENV{HOME}")
        else()
            message(FATAL_ERROR "CPM_SOURCE_CACHE=${_cache} starts with ~ but no home "
                "directory is set: give an absolute path.")
        endif()
        string(REGEX REPLACE "^~" "${_home}" _cache "${_cache}")
    endif()
    get_filename_component(_cache "${_cache}" ABSOLUTE)
    set(CPM_SOURCE_CACHE "${_cache}" CACHE PATH "Shared download cache for third-party archives")
endif()

set(_cpm "${CPM_SOURCE_CACHE}/cpm/CPM_${ULSP_CPM_VERSION}.cmake")
set(_cpm_url
    "https://github.com/cpm-cmake/CPM.cmake/releases/download/v${ULSP_CPM_VERSION}/CPM.cmake")

if(NOT EXISTS "${_cpm}")
    if(ULSP_DEPS_OFFLINE)
        message(FATAL_ERROR "ULSP_DEPS_OFFLINE=ON but ${_cpm} is not cached. Configure once "
            "with network (`bin/dev deps`), or point CPM_SOURCE_CACHE at a populated cache.")
    endif()
    ulsp_download_pinned("${_cpm_url}" ${ULSP_CPM_SHA256} "${_cpm}")
endif()
file(SHA256 "${_cpm}" _cpm_have)
if(NOT _cpm_have STREQUAL ULSP_CPM_SHA256)
    message(FATAL_ERROR "${_cpm}: sha256 ${_cpm_have}, expected ${ULSP_CPM_SHA256}. "
        "The cached CPM.cmake is corrupt or from another release: delete it and re-configure.")
endif()

# FetchContent fetches in this process, not in a CMake project and a build of its own for each of
# the 64 archives: the release's configure takes 38 s and not 51 on Linux, 43 and not 84 on macOS.
# As a default, because CPM.cmake sets its policies itself. CMake before 3.30 has none of it.
set(CMAKE_POLICY_DEFAULT_CMP0168 NEW)
include("${_cpm}")
