# Universal LSP + graph-lite — root build.
#
# Layout mirrors the dependency direction, which is one-way and enforced:
#   graph-lite/  embeddable graph library — depends on NOTHING in this repo
#   engine/      LSP daemon core         — depends on graph-lite
#   analysis/    LSP concepts -> graph   — the only place both vocabularies meet
#   daemon/ cli/ thin entrypoints
# `scripts/lint/graph-lite-boundary.ts` fails the gate if that direction reverses.
cmake_minimum_required(VERSION 3.24)

# The version is the engine's header's, the one place that states it. A release that bumped this
# file as well looked like a change of the build to everything that watches for one.
file(STRINGS engine/include/engine/version.h ulsp_version REGEX "define ULSP_VERSION_STRING")
if(NOT ulsp_version MATCHES "\"([0-9]+\\.[0-9]+\\.[0-9]+)\"")
    message(FATAL_ERROR "engine/include/engine/version.h: no ULSP_VERSION_STRING \"X.Y.Z\"")
endif()
project(universal-lsp
    VERSION ${CMAKE_MATCH_1}
    DESCRIPTION "One fast, low-memory LSP + MCP engine for many languages, plus graph-lite"
    LANGUAGES CXX C)

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS engine/include/engine/version.h)

if(PROJECT_SOURCE_DIR STREQUAL PROJECT_BINARY_DIR)
    message(FATAL_ERROR "In-source builds are not allowed. Use `bin/check` or `cmake --preset dev`.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

set(CMAKE_POSITION_INDEPENDENT_CODE ON)

list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")

option(ULSP_BUILD_TESTS "Build the test suites" ON)
option(ULSP_WERROR      "Treat compiler warnings as errors" ON)
option(ULSP_SANITIZE    "Sanitizers to enable: OFF | address | undefined | address,undefined | thread | fuzzer-no-link,address" "OFF")
option(ULSP_BUILD_FUZZ  "Build the libFuzzer targets (clang only; tests/analysis, tests/engine/fuzz)" OFF)

include(CrossBuild)
include(BuildSpeed)
include(LibraryType)
include(ReleaseStatic)
include(StdLibrary)
include(CompilerWarnings)
include(Sanitizers)
include(ThirdParty)

set(GRAPH_LITE_PRIVATE_LIBRARIES ulsp_warnings ulsp_sanitizers)
add_subdirectory(graph-lite)
add_subdirectory(engine)
add_subdirectory(analysis)
add_subdirectory(daemon)
add_subdirectory(cli)

if(ULSP_BUILD_TESTS)
    include(TestRuntimePath)
    include(CTest)
    include(Dependencies)
    add_subdirectory(tests)
endif()
