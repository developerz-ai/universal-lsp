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
# The version the library reports is said once, in graph-lite/CMakeLists.txt:
# a private rebuild of its sources takes the same definitions from the target.
get_target_property(graph_lite_version_definitions graph-lite COMPILE_DEFINITIONS)
list(FILTER graph_lite_version_definitions INCLUDE REGEX "^GRAPH_LITE_BINARY_VERSION_")
list(TRANSFORM graph_lite_internal_sources PREPEND "${CMAKE_SOURCE_DIR}/graph-lite/")
add_library(graph_lite_internal STATIC ${graph_lite_internal_sources})
target_include_directories(graph_lite_internal PUBLIC
    ${CMAKE_SOURCE_DIR}/graph-lite/include ${CMAKE_SOURCE_DIR}/graph-lite/src)
# GRAPH_LITE_TEST_SLOT_LIMIT: kMaxSlots is a variable here, never in the library.
# GRAPH_LITE_TEST_EDGE_END_COPY_LIMIT: likewise the cap on a load's edge-end copy.
target_compile_definitions(graph_lite_internal PUBLIC
    GRAPH_LITE_STATIC GRAPH_LITE_TEST_SLOT_LIMIT GRAPH_LITE_TEST_EDGE_END_COPY_LIMIT PRIVATE
    ${graph_lite_version_definitions})
target_link_libraries(graph_lite_internal PRIVATE graph_lite_xxhash ulsp_warnings ulsp_sanitizers)
if(WIN32)
    target_link_libraries(graph_lite_internal PRIVATE advapi32 ntdll)
endif()
# The Debug STL of Microsoft allocates iterator proxies inside noexcept container
# constructors. The allocation sweeps must exercise the graph's own failure
# behavior using the production iterator ABI, and so with a gtest of that ABI.
set(graph_lite_internal_gtest graph_lite_probe_gtest)
if(ULSP_ALLOC_PROBE_RELEASE_STL)
    set(gtest_src "${googletest_SOURCE_DIR}/googletest")
    add_library(graph_lite_probe_gtest STATIC
        "${gtest_src}/src/gtest-all.cc" "${gtest_src}/src/gtest_main.cc")
    target_include_directories(graph_lite_probe_gtest SYSTEM PUBLIC "${gtest_src}/include")
    target_include_directories(graph_lite_probe_gtest PRIVATE "${gtest_src}")
    if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" OR CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
        target_compile_options(graph_lite_probe_gtest PRIVATE /EHsc)
    endif()
else()
    add_library(graph_lite_probe_gtest INTERFACE)
    target_link_libraries(graph_lite_probe_gtest INTERFACE GTest::gtest_main)
endif()
ulsp_stl_abi(graph_lite_probe_gtest release)
ulsp_stl_abi(graph_lite_internal release)
# The same sources as graph-lite, compiled a second time: kept out of
# compile_commands.json so tooling (clang-tidy in CI, clangd) sees each library
# source once, under the library's own flags, instead of linting it twice.
set_target_properties(graph_lite_internal PROPERTIES EXPORT_COMPILE_COMMANDS OFF)
ulsp_add_test(graph_lite_store_csr_test
    SOURCES store_csr_test.cpp store_csr_builders_test.cpp huge_pages_test.cpp
    LINK    graph_lite_internal
    GTEST_MAIN ${graph_lite_internal_gtest})

# Complexity bounds asserted as counts (probes, records, allocated bytes):
# chosen hash keys, overlay records, live degree, delete-only reclamation, walk
# working sets, and property churn.
ulsp_add_test(graph_lite_store_bounds_test
    SOURCES store_bounds_test.cpp properties_bounds_test.cpp
    LINK    graph_lite_internal
    GTEST_MAIN ${graph_lite_internal_gtest})

# Allocation-failure suite: a refusal at any allocation point of a mutating
# entry point surfaces as a status code (OOM from create), never as an
# exception escaping the C boundary.
ulsp_add_test(graph_lite_alloc_test
    SOURCES alloc_failure_test.cpp
    LINK    graph_lite_internal
    GTEST_MAIN ${graph_lite_internal_gtest})

# The model and typed-property suites: same public header, store internals
# invisible.
ulsp_add_test(graph_lite_model_test
    SOURCES model_test.cpp
    LINK    graph-lite::graph-lite)

ulsp_add_test(graph_lite_model_properties_test
    SOURCES model_properties_test.cpp
    LINK    graph_lite_internal
    GTEST_MAIN ${graph_lite_internal_gtest})

ulsp_add_test(graph_lite_traversal_test
    SOURCES traversal_test.cpp
    LINK    graph-lite::graph-lite)

# Persistence contract: golden v2 bytes, version refusal, truncation sweep,
# round-trip properties and replacement atomicity. graph_lite_xxhash: the
# test-side writer (persistence_image.h) seals crafted files itself.
ulsp_add_test(graph_lite_persistence_test
    SOURCES persistence_test.cpp
    LINK    graph-lite::graph-lite graph_lite_xxhash
    LABELS  concurrency)
target_compile_definitions(graph_lite_persistence_test PRIVATE
    GRAPH_LITE_FIXTURE_DIR="${CMAKE_SOURCE_DIR}/tests/graph-lite/fixtures")
if(WIN32)
    # Compile a private copy so the publication hook is never present in the shipped DLL.
    get_target_property(graph_lite_windows_sources graph-lite SOURCES)
    list(TRANSFORM graph_lite_windows_sources PREPEND "${CMAKE_SOURCE_DIR}/graph-lite/")
    add_library(graph_lite_windows_test_library STATIC ${graph_lite_windows_sources})
    target_include_directories(graph_lite_windows_test_library PUBLIC ${CMAKE_SOURCE_DIR}/graph-lite/include)
    target_compile_definitions(graph_lite_windows_test_library PRIVATE GRAPH_LITE_BUILD GRAPH_LITE_TEST_PUBLICATION_HOOK
        ${graph_lite_version_definitions})
    target_link_libraries(graph_lite_windows_test_library PRIVATE graph_lite_xxhash ulsp_warnings ulsp_sanitizers advapi32 ntdll)
    ulsp_add_test(graph_lite_persistence_windows_test
        SOURCES persistence_windows_test.cpp persistence_windows_load_test.cpp
        LINK graph_lite_windows_test_library)
    target_compile_definitions(graph_lite_persistence_windows_test PRIVATE GRAPH_LITE_BUILD)
    # The test reads and rewrites DACLs and reparse points itself.
    target_link_libraries(graph_lite_persistence_windows_test PRIVATE advapi32 ntdll)
endif()
# Load refusals: bit-flip sweep, checksum-valid structural damage, layout.
ulsp_add_test(graph_lite_persistence_load_test
    SOURCES persistence_load_test.cpp
    LINK graph-lite::graph-lite graph_lite_xxhash)

# Every bit flipped, every length cut, every byte changed under right checksums,
# on small files that hold every section. Links the internals to skip the file.
ulsp_add_test(graph_lite_persistence_exhaustive_test
    SOURCES persistence_exhaustive_test.cpp
    LINK    graph_lite_internal graph_lite_xxhash
    GTEST_MAIN ${graph_lite_internal_gtest})

# A loaded graph reads from the file mapping and stays fully mutable.
ulsp_add_test(graph_lite_persistence_mapping_test
    SOURCES persistence_mapping_test.cpp
    LINK graph-lite::graph-lite graph_lite_xxhash)
target_compile_definitions(graph_lite_persistence_load_test PRIVATE
    GRAPH_LITE_FIXTURE_DIR="${CMAKE_SOURCE_DIR}/tests/graph-lite/fixtures")

# Saves and loads under allocation refusal: nothing staged, opened or mapped
# outlives a refused call.
ulsp_add_test(graph_lite_persistence_alloc_test
    SOURCES persistence_alloc_test.cpp
    LINK    graph_lite_internal graph_lite_xxhash
    GTEST_MAIN ${graph_lite_internal_gtest})

if(NOT WIN32)
    # POSIX destination-directory policy under the distribution-default umask.
    ulsp_add_test(graph_lite_persistence_permissions_test
        SOURCES persistence_permissions_test.cpp
        LINK graph-lite::graph-lite
        ISOLATED "its tests set the umask and the working directory")
    target_include_directories(graph_lite_persistence_permissions_test PRIVATE
        ${CMAKE_SOURCE_DIR}/graph-lite/src)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_library(graph_lite_failure_injection SHARED persistence_failure_injection.cpp)
    target_link_libraries(graph_lite_failure_injection PRIVATE ${CMAKE_DL_LIBS})
    ulsp_add_test(graph_lite_persistence_failure_test
        SOURCES persistence_failure_test.cpp
        LINK graph_lite_failure_injection graph-lite::graph-lite graph_lite_xxhash)
    add_dependencies(graph_lite_persistence_failure_test graph_lite_failure_injection)
    target_compile_definitions(graph_lite_persistence_failure_test PRIVATE
        GRAPH_LITE_FAILURE_INJECTION="$<TARGET_FILE:graph_lite_failure_injection>")

    # > 256 MiB file, resident growth measured from /proc. Writes ~300 MiB, so
    # it is labelled `integration`, not `unit` — hence not ulsp_add_test, whose
    # label is fixed. Same registration otherwise.
    add_executable(graph_lite_persistence_big_file_test persistence_big_file_test.cpp)
    ulsp_test_objects(objects GTest::gtest_main graph-lite::graph-lite graph_lite_xxhash)
    target_link_libraries(graph_lite_persistence_big_file_test PRIVATE graph-lite::graph-lite
        graph_lite_xxhash GTest::gtest_main ${objects} ulsp_warnings ulsp_sanitizers)
    gtest_discover_tests(graph_lite_persistence_big_file_test
        TEST_PREFIX "graph_lite_persistence_big_file_test."
        PROPERTIES LABELS "integration"
        DISCOVERY_TIMEOUT 30)

    # Crash consistency: kill a save at every filesystem step, expect old-or-new.
    # And loads of a file the system will not read back whole.
    ulsp_add_test(graph_lite_persistence_crash_test
        SOURCES persistence_crash_test.cpp persistence_read_fault_test.cpp
        LINK graph_lite_failure_injection graph-lite::graph-lite graph_lite_xxhash)
    add_dependencies(graph_lite_persistence_crash_test graph_lite_failure_injection)
    target_compile_definitions(graph_lite_persistence_crash_test PRIVATE
        GRAPH_LITE_FAILURE_INJECTION="$<TARGET_FILE:graph_lite_failure_injection>")
endif()

# Where the platform's save writes at an offset the test can fail: Linux only.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
# The save path linked statically, so the test binary's own write/mkdirat
# definitions interpose on the library's calls.
ulsp_add_test(graph_lite_offset_save_test SOURCES persistence_offset_save_test.cpp
    LINK graph_lite_internal
    GTEST_MAIN ${graph_lite_internal_gtest})
endif()

# libFuzzer targets (tests/graph-lite/fuzz/), under the repo's one fuzz switch:
# the build that makes every other fuzzer makes these too. Off by default:
# they need Clang, and a fuzz build is its own build tree.
if(ULSP_BUILD_FUZZ)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "ULSP_BUILD_FUZZ=ON needs Clang for libFuzzer, but the compiler "
            "is ${CMAKE_CXX_COMPILER_ID}. Configure with -DCMAKE_CXX_COMPILER=clang++.")
    endif()
    add_subdirectory(fuzz)
endif()

# Batches, reservations and out-of-order ids: batch-applied graphs equal the
# same operations applied one call at a time, refusals are atomic.
ulsp_add_test(graph_lite_batch_test
    SOURCES batch_test.cpp
    LINK    graph-lite::graph-lite)

if(UNIX)
    # The benchmark comparison says what it could not compare, over fake benches.
    add_test(NAME graph_lite_compare_script_test
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/compare_script_test.sh
            ${CMAKE_SOURCE_DIR}/graph-lite/bench/compare.sh)
    set_tests_properties(graph_lite_compare_script_test PROPERTIES LABELS "unit")
endif()

# Batch apply, compact and install under allocation refusal at every point.
ulsp_add_test(graph_lite_batch_alloc_test
    SOURCES batch_alloc_test.cpp
    LINK    graph_lite_internal
    GTEST_MAIN ${graph_lite_internal_gtest})

# Snapshots: frozen answers, READ_ONLY writes, reference counting, and
# compaction handed over by graph_lite_compact.
ulsp_add_test(graph_lite_snapshot_test
    SOURCES snapshot_test.cpp
    LINK    graph-lite::graph-lite)

# Replacing a live node by one of another tag (remove, add, rewire) on a
# loaded and a compacted base: no trace of the old node, and saves, loads,
# compactions, snapshots and batches agree.
ulsp_add_test(graph_lite_replace_test
    SOURCES replace_test.cpp
    LINK    graph-lite::graph-lite)

# The thread contract under load: readers on snapshots, one writer, builder
# threads and a compactor at once. The `concurrency` label is what the
# ThreadSanitizer lane selects by.
ulsp_add_test(graph_lite_concurrency_test
    SOURCES concurrency_test.cpp
    LINK    graph-lite::graph-lite
    LABELS  concurrency)

# Random operation sequences against a plain model of maps, also while other
# threads read their snapshots; then with every allocation of every call refused.
ulsp_add_test(graph_lite_op_sequence_test
    SOURCES op_sequence_test.cpp
    LINK    graph-lite::graph-lite
    LABELS  concurrency)
# Not under ThreadSanitizer: alloc_probe.hpp replaces operator new, and so does
# clang's runtime for it, which is linked in whole: a duplicate symbol. The suite
# has one thread. AddressSanitizer's operators are weak, and give way.
if(NOT ULSP_SANITIZE STREQUAL "thread")
    ulsp_add_test(graph_lite_op_sequence_alloc_test
        SOURCES op_sequence_alloc_test.cpp
        LINK    graph_lite_internal
        GTEST_MAIN ${graph_lite_internal_gtest})
endif()

# Whole-graph algorithms against naive references and fixtures.
ulsp_add_test(graph_lite_algo_test
    SOURCES algo_test.cpp
    LINK    graph-lite::graph-lite)

# The algorithms under the allocator: refusals write nothing, and size queries,
# zero starts and isolated starts allocate nothing graph-sized. Own binary:
# alloc_probe.hpp replaces operator new process-wide.
ulsp_add_test(graph_lite_algo_alloc_test
    SOURCES algo_alloc_test.cpp
    LINK    graph_lite_internal
    GTEST_MAIN ${graph_lite_internal_gtest})

# Walk kernels: bidirectional paths, filter handles, visited-set shapes,
# million-node chains, cross-thread determinism.
# What the algorithms' filtered copy asks of the allocator; own binary as above.
ulsp_add_test(graph_lite_subgraph_alloc_test
    SOURCES subgraph_alloc_test.cpp
    LINK    graph_lite_internal
    GTEST_MAIN ${graph_lite_internal_gtest})

ulsp_add_test(graph_lite_walk_kernels_test
    SOURCES walk_kernels_test.cpp
    LINK    graph-lite::graph-lite
    LABELS  concurrency)

# graph-lite.hpp RAII over snapshots, batches, filters, cursors, algorithms.
ulsp_add_test(graph_lite_hpp_handles_test
    SOURCES hpp_handles_test.cpp
    LINK    graph-lite::graph-lite)

# The thread hand-off driven step by step: compaction offers in orders only
# threads produce, the snapshot cache, reservations across saves. Internals.
ulsp_add_test(graph_lite_coordination_test
    SOURCES coordination_test.cpp
    LINK    graph_lite_internal
    GTEST_MAIN ${graph_lite_internal_gtest})
