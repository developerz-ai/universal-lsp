# CPM.cmake — the dependency layer under cmake/ThirdParty.cmake. MIT. Pinned by
# version AND sha256, like every other third-party input: a moved release asset
# fails the configure instead of changing what the build runs.
#
# CPM_SOURCE_CACHE is where every fetched archive lands, shared by every build
# tree, worktree and CI run on the box. Resolution order: -DCPM_SOURCE_CACHE,
# $CPM_SOURCE_CACHE, $XDG_CACHE_HOME/CPM, ~/.cache/CPM.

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
    # Absolute, with a leading ~ expanded: CI sets CPM_SOURCE_CACHE=~/.cache/CPM.
    get_filename_component(_cache "${_cache}" ABSOLUTE)
    set(CPM_SOURCE_CACHE "${_cache}" CACHE PATH "Shared download cache for third-party archives")
endif()

set(_cpm "${CPM_SOURCE_CACHE}/cpm/CPM_${ULSP_CPM_VERSION}.cmake")
set(_cpm_url
    "https://github.com/cpm-cmake/CPM.cmake/releases/download/v${ULSP_CPM_VERSION}/CPM.cmake")

if(EXISTS "${_cpm}")
    file(SHA256 "${_cpm}" _cpm_have)
    if(NOT _cpm_have STREQUAL ULSP_CPM_SHA256)
        message(FATAL_ERROR "${_cpm}: sha256 ${_cpm_have}, expected ${ULSP_CPM_SHA256}. "
            "The cached CPM.cmake is corrupt or from another release: delete it and re-configure.")
    endif()
elseif(ULSP_DEPS_OFFLINE)
    message(FATAL_ERROR "ULSP_DEPS_OFFLINE=ON but ${_cpm} is not cached. Configure once "
        "with network (`bin/dev deps`), or point CPM_SOURCE_CACHE at a populated cache.")
else()
    file(DOWNLOAD "${_cpm_url}" "${_cpm}.part"
        EXPECTED_HASH SHA256=${ULSP_CPM_SHA256} STATUS _status TLS_VERIFY ON)
    list(GET _status 0 _code)
    if(NOT _code EQUAL 0)
        file(REMOVE "${_cpm}.part")
        list(GET _status 1 _why)
        message(FATAL_ERROR "Downloading CPM.cmake from ${_cpm_url} failed: ${_why}. "
            "Check network access, or configure with -DULSP_DEPS_OFFLINE=ON against a "
            "populated CPM_SOURCE_CACHE.")
    endif()
    file(RENAME "${_cpm}.part" "${_cpm}")
endif()

include("${_cpm}")
