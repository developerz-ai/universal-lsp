# graph-lite — embeddable property-graph storage + traversal.
#
# This file configures standalone as well as as a subdirectory. That is not a
# convenience: the repo-extraction decision (docs/spec.md phase 14) is only
# cheap if graph-lite never grows a dependency on the parent build, and the
# cheapest way to keep that true is for `cmake -S graph-lite` to work today.
#     cmake -S graph-lite -B build/graph-lite && cmake --build build/graph-lite
cmake_minimum_required(VERSION 3.24)

# Standalone mode: this directory IS the source root.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(graph-lite VERSION 0.2.6 DESCRIPTION "Embeddable property-graph library" LANGUAGES CXX) # x-release-please-version
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
endif()

# A language that is enabled here is not enabled for the project around, which links the library.
get_property(graph_lite_languages GLOBAL PROPERTY ENABLED_LANGUAGES)
if(NOT CXX IN_LIST graph_lite_languages)
    message(FATAL_ERROR "graph-lite is compiled as C++, whatever uses it. "
        "Enable that in the project that adds it: project(<name> LANGUAGES C CXX)")
endif()

# Versioned independently of the LSP engine, per docs/spec.md §2.
set(GRAPH_LITE_VERSION 0.2.6) # x-release-please-version
set(GRAPH_LITE_VERSION_MAJOR 0) # x-release-please-major
set(GRAPH_LITE_VERSION_MINOR 2) # x-release-please-minor
set(GRAPH_LITE_VERSION_PATCH 6) # x-release-please-patch

# xxHash (BSD-2, graph-lite/third_party/xxhash) — the library's only vendored
# file, inlined into one translation unit. SYSTEM: its warnings are upstream's,
# not ours, and -Werror must not make a vendored header fork.
add_library(graph_lite_xxhash INTERFACE)
target_include_directories(graph_lite_xxhash SYSTEM INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/xxhash)

# The public surface is C (graph-lite.h); graph-lite.hpp is header-only
# ergonomics over it and exports nothing. Sources may be C++ internally — the ABI
# is what is constrained, not the implementation language.
#
# SHARED unless the embedding build says otherwise: bindings load the library
# through an FFI. A build that links one self-contained static executable sets
# GRAPH_LITE_LIBRARY_TYPE=STATIC.
set(GRAPH_LITE_LIBRARY_TYPE SHARED CACHE STRING "Library type: SHARED or STATIC")
if(NOT GRAPH_LITE_LIBRARY_TYPE MATCHES "^(SHARED|STATIC)$")
    message(FATAL_ERROR
        "GRAPH_LITE_LIBRARY_TYPE is '${GRAPH_LITE_LIBRARY_TYPE}'; it must be SHARED or STATIC.")
endif()
add_library(graph-lite ${GRAPH_LITE_LIBRARY_TYPE}
    src/version.cpp
    src/id_rank.cpp
    src/huge_pages.cpp
    src/intern.cpp
    src/base_segment.cpp
    src/delta.cpp
    src/u64_map.cpp
    src/column.cpp
    src/columns.cpp
    src/store.cpp
    src/store_compact.cpp
    src/store_slots.cpp
    src/store_rebase.cpp
    src/coordination.cpp
    src/store_bulk.cpp
    src/batch.cpp
    src/batch_apply.cpp
    src/graph.cpp
    src/model.cpp
    src/cursor.cpp
    src/traversal.cpp
    src/paths.cpp
    src/filter.cpp
    src/visited.cpp
    src/subgraph.cpp
    src/algo_rank.cpp
    src/algo_components.cpp
    src/algo_labels.cpp
    src/algo_reach.cpp
    src/mapped_file.cpp
    src/persistence.cpp
    src/persistence_hash.cpp
    src/persistence_encode.cpp
    src/persistence_layout.cpp
    src/persistence_decode.cpp
    src/persistence_replace.cpp)
add_library(graph-lite::graph-lite ALIAS graph-lite)

target_include_directories(graph-lite PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)

target_compile_features(graph-lite PUBLIC cxx_std_20)
# GRAPH_LITE_PRIVATE_LIBRARIES: what a build around this one compiles it with, its warnings or a
# sanitizer. Empty unless that build sets it: a target of its own named here is a library that
# nobody else's linker finds.
target_link_libraries(graph-lite PRIVATE graph_lite_xxhash ${GRAPH_LITE_PRIVATE_LIBRARIES})
# advapi32: SetEntriesInAclW for owner-only staging permissions.
# ntdll: NtCreateFile and NtSetInformationFile for handle-relative publication.
if(WIN32)
    target_link_libraries(graph-lite PRIVATE advapi32 ntdll)
endif()
# Static: no dllimport/dllexport on Windows, for the library or its consumers
# (include/graph-lite/core.h). A consumer that sees dllimport links against
# __imp_ symbols no static library defines.
if(GRAPH_LITE_LIBRARY_TYPE STREQUAL "STATIC")
    target_compile_definitions(graph-lite PUBLIC GRAPH_LITE_STATIC)
endif()
target_compile_definitions(graph-lite PRIVATE
    GRAPH_LITE_BUILD
    GRAPH_LITE_BINARY_VERSION_MAJOR=${GRAPH_LITE_VERSION_MAJOR}
    GRAPH_LITE_BINARY_VERSION_MINOR=${GRAPH_LITE_VERSION_MINOR}
    GRAPH_LITE_BINARY_VERSION_PATCH=${GRAPH_LITE_VERSION_PATCH}
    GRAPH_LITE_BINARY_VERSION_STRING="${GRAPH_LITE_VERSION}")
set_target_properties(graph-lite PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES
    VERSION ${GRAPH_LITE_VERSION})

# Install: the library plus every public header. graph-lite.h is the umbrella
# embedders include; it pulls in include/graph-lite/*.h, so the directory ships
# whole and its layout is part of the install.
include(GNUInstallDirs)
install(TARGETS graph-lite
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES include/graph-lite.h include/graph-lite.hpp
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(DIRECTORY include/graph-lite/
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/graph-lite
    FILES_MATCHING PATTERN "*.h" PATTERN "*.hpp")
# The binary redistributes xxHash compiled in: BSD-2 requires its notice to
# travel with it, beside graph-lite's own MIT license.
install(FILES LICENSE
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/graph-lite)
install(FILES third_party/xxhash/LICENSE
    DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/graph-lite
    RENAME LICENSE.xxhash)

# Dependency-free smoke tests: nothing outside graph-lite/, no GTest, no
# network fetch. Only active in standalone mode.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    enable_testing()
    add_subdirectory(tests)
endif()

# The numbers behind docs/graph-lite/benchmark.md come from here. EXCLUDE_FROM_ALL:
# measuring is an explicit act (`cmake --build --preset release --target
# graph_lite_bench`), not something every build should pay for.
add_executable(graph_lite_bench EXCLUDE_FROM_ALL bench/store_bench.cpp)
target_link_libraries(graph_lite_bench PRIVATE graph-lite ${GRAPH_LITE_PRIVATE_LIBRARIES})
add_executable(graph_lite_algo_bench EXCLUDE_FROM_ALL bench/algo_bench.cpp)
target_link_libraries(graph_lite_algo_bench PRIVATE graph-lite ${GRAPH_LITE_PRIVATE_LIBRARIES})
add_executable(graph_lite_load_bench EXCLUDE_FROM_ALL bench/load_bench.cpp)
target_link_libraries(graph_lite_load_bench PRIVATE graph-lite ${GRAPH_LITE_PRIVATE_LIBRARIES})
add_executable(graph_lite_property_bench EXCLUDE_FROM_ALL bench/property_bench.cpp)
target_link_libraries(graph_lite_property_bench PRIVATE graph-lite ${GRAPH_LITE_PRIVATE_LIBRARIES})

# No `target_link_libraries(graph-lite PUBLIC <anything from this repo>)`, ever.
# Dependencies flow one way: engine -> graph-lite. Guard: scripts/lint/graph-lite-boundary.ts
