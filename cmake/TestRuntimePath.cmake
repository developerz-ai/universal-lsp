# gtest_discover_tests runs every suite right after it links, so the build tree's
# binaries must find the shared graph-lite on their own. CMake gives them a
# build-tree RPATH by default; these three settings take it away, and the only sign
# is a loader error in the middle of the build ("cannot open shared object file:
# libgraph-lite.so", #221). Refuse them here, by name.
if(NOT WIN32 AND GRAPH_LITE_LIBRARY_TYPE STREQUAL "SHARED")
    foreach(setting CMAKE_SKIP_RPATH CMAKE_SKIP_BUILD_RPATH CMAKE_BUILD_WITH_INSTALL_RPATH)
        if(${setting})
            message(FATAL_ERROR
                "${setting}=${${setting}} leaves the test binaries no path to the shared graph-lite "
                "library, so test discovery fails at build time. Drop it (cmake -U${setting}), or "
                "configure with -DGRAPH_LITE_LIBRARY_TYPE=STATIC or -DULSP_BUILD_TESTS=OFF.")
        endif()
    endforeach()
endif()
