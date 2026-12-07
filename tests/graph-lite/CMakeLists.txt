# The C translation unit is compiled as C and linked into the C++ test binary:
# that is what proves the public header is usable from a non-C++ caller.
ulsp_add_test(graph_lite_version_test
    SOURCES version_test.cpp c_abi_test.c c_abi_concurrency_test.c
    LINK    graph-lite::graph-lite)

# Mutation-consistency suite: a shadow adjacency model is compared against the
# store after every operation of a fixed-seed churn.
ulsp_add_test(graph_lite_store_test
    SOURCES store_test.cpp
    LINK    graph-lite::graph-lite)

# CSR base + overlay internals: a shadow model compared after every operation,
# forced compaction, the rank bitmap, and every builder under allocation
# refusal. Links a static build of the library's own sources, because the
# shared library exports only the C header and these tests read the segments.
get_target_property(graph_lite_internal_sources graph-lite SOURCES)
list(TRANSFORM graph_lite_internal_sources PREPEND "${CMAKE_SOURCE_DIR}/graph-lite/")
add_library(graph_lite_internal STATIC ${graph_lite_internal_sources})
target_include_directories(graph_lite_internal PUBLIC
    ${CMAKE_SOURCE_DIR}/graph-lite/include ${CMAKE_SOURCE_DIR}/graph-lite/src)
target_compile_definitions(graph_lite_internal PUBLIC GRAPH_LITE_BUILD PRIVATE
    GRAPH_LITE_BINARY_VERSION_MAJOR=0 GRAPH_LITE_BINARY_VERSION_MINOR=2
    GRAPH_LITE_BINARY_VERSION_PATCH=0 GRAPH_LITE_BINARY_VERSION_STRING="0.2.0")
target_link_libraries(graph_lite_internal PRIVATE ulsp_warnings ulsp_sanitizers)
if(WIN32)
    target_link_libraries(graph_lite_internal PRIVATE advapi32 ntdll)
endif()
ulsp_add_test(graph_lite_store_csr_test
    SOURCES store_csr_test.cpp store_csr_builders_test.cpp
    LINK    graph_lite_internal)

# Allocation-failure suite: a refusal at any allocation point of a mutating
# entry point surfaces as a status code (OOM from create), never as an
# exception escaping the C boundary.
ulsp_add_test(graph_lite_alloc_test
    SOURCES alloc_failure_test.cpp
    LINK    graph-lite::graph-lite)

# The model and typed-property suites: same public header, store internals
# invisible.
ulsp_add_test(graph_lite_model_test
    SOURCES model_test.cpp
    LINK    graph-lite::graph-lite)

ulsp_add_test(graph_lite_model_properties_test
    SOURCES model_properties_test.cpp
    LINK    graph-lite::graph-lite)

ulsp_add_test(graph_lite_traversal_test
    SOURCES traversal_test.cpp
    LINK    graph-lite::graph-lite)

# v1 persistence contract: golden bytes, strict refusal, checksum, truncation
# sweep, round-trip properties and replacement atomicity.
ulsp_add_test(graph_lite_persistence_test
    SOURCES persistence_test.cpp
    LINK    graph-lite::graph-lite)
target_compile_definitions(graph_lite_persistence_test PRIVATE
    GRAPH_LITE_FIXTURE_DIR="${CMAKE_SOURCE_DIR}/tests/graph-lite/fixtures")
if(WIN32)
    # Compile a private copy so the publication hook is never present in the shipped DLL.
    get_target_property(graph_lite_windows_sources graph-lite SOURCES)
    list(TRANSFORM graph_lite_windows_sources PREPEND "${CMAKE_SOURCE_DIR}/graph-lite/")
    add_library(graph_lite_windows_test_library STATIC ${graph_lite_windows_sources})
    target_include_directories(graph_lite_windows_test_library PUBLIC ${CMAKE_SOURCE_DIR}/graph-lite/include)
    target_compile_definitions(graph_lite_windows_test_library PRIVATE GRAPH_LITE_BUILD GRAPH_LITE_TEST_PUBLICATION_HOOK
        GRAPH_LITE_BINARY_VERSION_MAJOR=0 GRAPH_LITE_BINARY_VERSION_MINOR=2
        GRAPH_LITE_BINARY_VERSION_PATCH=0 GRAPH_LITE_BINARY_VERSION_STRING="0.2.0")
    target_link_libraries(graph_lite_windows_test_library PRIVATE ulsp_warnings ulsp_sanitizers advapi32 ntdll)
    ulsp_add_test(graph_lite_persistence_windows_test
        SOURCES persistence_windows_test.cpp
        LINK graph_lite_windows_test_library)
    target_compile_definitions(graph_lite_persistence_windows_test PRIVATE GRAPH_LITE_BUILD)
    # The test reads and rewrites DACLs and reparse points itself.
    target_link_libraries(graph_lite_persistence_windows_test PRIVATE advapi32 ntdll)
endif()
ulsp_add_test(graph_lite_persistence_load_test
    SOURCES persistence_load_test.cpp
    LINK graph-lite::graph-lite)
target_compile_definitions(graph_lite_persistence_load_test PRIVATE
    GRAPH_LITE_FIXTURE_DIR="${CMAKE_SOURCE_DIR}/tests/graph-lite/fixtures")

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_library(graph_lite_failure_injection SHARED persistence_failure_injection.cpp)
    target_link_libraries(graph_lite_failure_injection PRIVATE ${CMAKE_DL_LIBS})
    ulsp_add_test(graph_lite_persistence_failure_test
        SOURCES persistence_failure_test.cpp
        LINK graph_lite_failure_injection graph-lite::graph-lite)
    add_dependencies(graph_lite_persistence_failure_test graph_lite_failure_injection)
    target_compile_definitions(graph_lite_persistence_failure_test PRIVATE
        GRAPH_LITE_FAILURE_INJECTION="$<TARGET_FILE:graph_lite_failure_injection>")
endif()

if(NOT WIN32)
# Build the same encoder with a small offset ceiling to exercise the complete
# save failure path without allocating several gigabytes in the test runner.
get_target_property(graph_lite_test_sources graph-lite SOURCES)
list(TRANSFORM graph_lite_test_sources PREPEND "${CMAKE_SOURCE_DIR}/graph-lite/")
add_library(graph_lite_small_offsets STATIC ${graph_lite_test_sources})
target_include_directories(graph_lite_small_offsets PUBLIC ${CMAKE_SOURCE_DIR}/graph-lite/include)
target_compile_definitions(graph_lite_small_offsets PRIVATE GRAPH_LITE_BUILD GRAPH_LITE_TEST_OFFSET_LIMIT=160
    GRAPH_LITE_BINARY_VERSION_MAJOR=0 GRAPH_LITE_BINARY_VERSION_MINOR=2
    GRAPH_LITE_BINARY_VERSION_PATCH=0 GRAPH_LITE_BINARY_VERSION_STRING="0.2.0")
target_link_libraries(graph_lite_small_offsets PRIVATE ulsp_warnings ulsp_sanitizers)
ulsp_add_test(graph_lite_offset_save_test SOURCES persistence_offset_save_test.cpp
    LINK graph_lite_small_offsets)
endif()

# Batches, reservations and out-of-order ids: batch-applied graphs equal the
# same operations applied one call at a time, refusals are atomic.
ulsp_add_test(graph_lite_batch_test
    SOURCES batch_test.cpp
    LINK    graph-lite::graph-lite)

# Batch apply, compact and install under allocation refusal at every point.
ulsp_add_test(graph_lite_batch_alloc_test
    SOURCES batch_alloc_test.cpp
    LINK    graph-lite::graph-lite)

# Snapshots: frozen answers, READ_ONLY writes, reference counting, and
# compaction handed over by graph_lite_compact.
ulsp_add_test(graph_lite_snapshot_test
    SOURCES snapshot_test.cpp
    LINK    graph-lite::graph-lite)

# The thread contract under load: readers on snapshots, one writer, builder
# threads and a compactor at once. Run it under -DULSP_SANITIZE=thread.
ulsp_add_test(graph_lite_concurrency_test
    SOURCES concurrency_test.cpp
    LINK    graph-lite::graph-lite)

# Whole-graph algorithms against naive references and fixtures.
ulsp_add_test(graph_lite_algo_test
    SOURCES algo_test.cpp
    LINK    graph-lite::graph-lite)

# Walk kernels: bidirectional paths, filter handles, visited-set shapes,
# million-node chains, cross-thread determinism.
ulsp_add_test(graph_lite_walk_kernels_test
    SOURCES walk_kernels_test.cpp
    LINK    graph-lite::graph-lite)

# graph-lite.hpp RAII over snapshots, batches, filters, cursors, algorithms.
ulsp_add_test(graph_lite_hpp_handles_test
    SOURCES hpp_handles_test.cpp
    LINK    graph-lite::graph-lite)
