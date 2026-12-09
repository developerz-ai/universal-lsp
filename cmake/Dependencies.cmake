# Test-only dependencies. The shipped binaries have none beyond libstdc++ —
# "runs with no network and no other developer tools installed" is a testable
# requirement (docs/spec.md §13), so nothing here may leak
# into a non-test target.
#
# Not a third_party/manifest.json row: that manifest lists what SHIPS (and is
# license-checked for it). Fetched through the same ulsp_fetch
# (cmake/ThirdParty.cmake), so it shares the CPM cache and the offline mode.

# Prefer a system GoogleTest so a distro package works with no download; fall
# back to a pinned fetch. Pin, never float: an unpinned test framework makes a
# red run ambiguous between "my change" and "their release".
# The MSVC ABI includes clang++ targeting Microsoft's STL. The allocation
# probes build GoogleTest with the production iterator ABI and need its sources.
if(MSVC OR CMAKE_CXX_SIMULATE_ID STREQUAL "MSVC")
    set(ULSP_ALLOC_PROBE_RELEASE_STL ON)
else()
    find_package(GTest QUIET)
endif()

if(ULSP_ALLOC_PROBE_RELEASE_STL OR NOT GTest_FOUND)
    ulsp_fetch(googletest
        https://github.com/google/googletest/archive/refs/tags/v1.17.0.tar.gz
        65fab701d9829d38cb77c14acdc431d2108bfdbf8979e40eb8ae567edf10b27c
        LICENSE
        EXCLUDE_FROM_ALL YES
        OPTIONS "INSTALL_GTEST OFF" "gtest_force_shared_crt ON")
endif()

include(GoogleTest)
