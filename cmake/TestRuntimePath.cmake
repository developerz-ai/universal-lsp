# gtest_discover_tests runs every suite right after it links, so the build tree's
# binaries must find the shared graph-lite on their own. CMake gives them a
# build-tree RPATH by default; these settings can take it away, and the only sign
# is a loader error in the middle of the build ("cannot open shared object file:
# libgraph-lite.so", #221). Only a warning: an RPATH set by hand may do as well.
if(NOT WIN32 AND GRAPH_LITE_LIBRARY_TYPE STREQUAL "SHARED")
    foreach(setting CMAKE_SKIP_RPATH CMAKE_SKIP_BUILD_RPATH CMAKE_BUILD_WITH_INSTALL_RPATH)
        if(${setting})
            message(WARNING
                "${setting}=${${setting}} may leave the test binaries no path to the shared graph-lite "
                "library. If test discovery then fails to load it, drop the setting "
                "(cmake -U${setting}), or configure with -DGRAPH_LITE_LIBRARY_TYPE=STATIC.")
        endif()
    endforeach()
endif()
