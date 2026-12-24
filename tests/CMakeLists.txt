# Tests mirror the repo's internal boundaries, on purpose:
#   tests/graph-lite/  generic graph correctness + persistence fuzz/crash-consistency.
#                      Zero LSP vocabulary — the forcing function for API cleanliness.
#   tests/engine/      protocol-level + scheduling tests.
#   tests/plugins/     per-language golden-file tests: feed a plugin a sample file,
#                      assert the scope tree / highlights / diagnostics match.

# Helpers any suite may use (tests/support). Compiled once, here, so a platform header one
# needs reaches no suite.
add_library(ulsp_test_support STATIC support/steps.cpp support/waits.cpp)
target_include_directories(ulsp_test_support PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/support)
target_link_libraries(ulsp_test_support PRIVATE ulsp_warnings ulsp_sanitizers)
# Which test of a process runs, how it ended and what it cost, for scripts/ctest.ts
# (support/test_record.cpp). An object library: its objects are linked into every suite whether
# or not one names a symbol of it, so the recorder registers itself in each. gtest's headers
# only: its symbols come from whichever gtest the suite links (GTEST_MAIN).
add_library(ulsp_test_record OBJECT support/test_record.cpp)
target_include_directories(ulsp_test_record SYSTEM PRIVATE
    $<TARGET_PROPERTY:GTest::gtest,INTERFACE_INCLUDE_DIRECTORIES>)
target_link_libraries(ulsp_test_record PRIVATE ulsp_warnings ulsp_sanitizers)

# The precompiled header of a suite that links `link`: a target of its own, one per layer,
# made when the first suite asks. gtest.h and the headers of the layer the suites test are
# most of what a suite costs to compile. A suite still names what it uses: clang-tidy reads
# it without this (scripts/lib/tidy-db.ts).
function(ulsp_test_pch out gtest_main link)
    set(layer gtest)
    set(library "")
    set(headers gtest/gtest.h memory string vector)
    if(link MATCHES "ulsp::(index|daemon|install)")
        set(layer index)
        set(library ulsp::index)
        list(APPEND headers engine/index/workspace_index.hpp engine/index/queries.hpp)
    elseif(link MATCHES "ulsp::analysis")
        set(layer analysis)
        set(library ulsp::analysis)
        list(APPEND headers analysis/extract/file_facts.hpp analysis/resolve/resolver.hpp)
    endif()
    # Not shared between two gtest builds: one of them may have another STL ABI.
    string(MAKE_C_IDENTIFIER "ulsp_test_pch_${layer}_${gtest_main}" pch)
    if(NOT TARGET ${pch})
        add_library(${pch} OBJECT "${PROJECT_SOURCE_DIR}/tests/support/pch.cpp")
        target_link_libraries(${pch} PRIVATE ${library} ${gtest_main} ulsp_warnings
            ulsp_sanitizers)
        # Compiled as an executable's code is, which is what reuses it: a compiler refuses a
        # precompiled header made with -fPIC in a file compiled with -fPIE.
        set_target_properties(${pch} PROPERTIES POSITION_INDEPENDENT_CODE OFF)
        target_compile_options(${pch} PRIVATE ${CMAKE_CXX_COMPILE_OPTIONS_PIE})
        ulsp_precompile(${pch} ${headers})
    endif()
    set(${out} ${pch} PARENT_SCOPE)
endfunction()

# One helper so every suite is registered with CTest the same way. A suite added
# by hand is a suite that eventually stops being run.
#
# CTest lists every test by itself, and `ctest` runs each in a process of its own. The gate, CI
# and bin/dev run that same list through scripts/ctest.ts, which puts neighbours of one suite in
# one process: 1,235 tests of the resolver compile their languages' queries a few times, not
# 1,235 times. So a test leaves the process as it found it.
function(ulsp_add_test name)
    # ISOLATED "<why>": a process for each test there too. For a suite that sets what the whole
    # process has (its environment, umask, directory, limits, signals), or tests a fresh process.
    # Proof that the others need none: `bun run scripts/ctest.ts --preset dev --shuffle 3`. For
    # one that asks for its process's peak memory: scripts/lint/peak-memory.ts, as no order tells.
    # LABELS adds to "unit" — e.g. `concurrency`, the suites the tsan lane runs.
    # PROCESSORS n: the suite saturates n cores itself (a pool sized to every
    # core), so ctest counts n of its `-j` slots for it. On a 4-core CI runner
    # at -j4 that runs it alone; on a bigger box it still shares.
    # LISTED_CASES: the suite's cases are a list it reads as it runs (ValuesIn), most often from
    # a library: every language, every plugin. Its tests are listed when it is linked, so it
    # links again when a library changes, shared or not; a new language would have no test.
    # Guard: scripts/lint/listed-cases.ts.
    cmake_parse_arguments(T "LISTED_CASES" "PROCESSORS;GTEST_MAIN;ISOLATED" "SOURCES;LINK;LABELS"
        ${ARGN})
    if(T_ISOLATED)
        list(APPEND T_LABELS isolated)
    elseif("ISOLATED" IN_LIST ARGN)
        message(FATAL_ERROR "${name}: ISOLATED needs its reason")
    endif()
    set(processors)
    if(T_PROCESSORS)
        set(processors PROCESSORS ${T_PROCESSORS})
    endif()
    if(NOT T_GTEST_MAIN)
        set(T_GTEST_MAIN GTest::gtest_main)
    endif()
    add_executable(${name} ${T_SOURCES})
    if(WIN32) # narrow strings are UTF-8, as in the programs that ship (cli/, daemon/)
        target_sources(${name} PRIVATE "${PROJECT_SOURCE_DIR}/cmake/Utf8.manifest")
    endif()
    # ulsp_test_support: helpers every suite may use, whatever its subsystem.
    target_link_libraries(${name} PRIVATE ${T_LINK} ${T_GTEST_MAIN} ulsp_test_support
        ulsp_test_record ulsp_warnings ulsp_sanitizers)
    if(ULSP_PRECOMPILE)
        ulsp_test_pch(pch "${T_GTEST_MAIN}" "${T_LINK}")
        target_precompile_headers(${name} REUSE_FROM ${pch})
        foreach(source IN LISTS T_SOURCES)
            if(source MATCHES "\\.c$")
                set_source_files_properties(${source} PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
            endif()
        endforeach()
    endif()
    if(T_LISTED_CASES)
        set_target_properties(${name} PROPERTIES LINK_DEPENDS_NO_SHARED OFF)
    endif()
    gtest_discover_tests(${name}
        # Prefix ctest names with the suite name (graph_lite_store_test.Store…)
        # so scoped runs select by the subsystem prefixes in scripts/lib/affected.ts.
        TEST_PREFIX "${name}."
        PROPERTIES LABELS "unit" ${processors}
        DISCOVERY_TIMEOUT 30)
    if(T_LABELS)
        # gtest_discover_tests passes PROPERTIES through a command line that
        # flattens lists, so a second label would arrive as a property name.
        # Instead, label the discovered tests (`<name>_TESTS`, set by the
        # discovery file) from an include CTest reads after it.
        set(labels_file "${CMAKE_CURRENT_BINARY_DIR}/${name}_labels.cmake")
        file(WRITE "${labels_file}"
            "if(DEFINED ${name}_TESTS)\n"
            "  set_tests_properties(\${${name}_TESTS} PROPERTIES LABELS \"unit;${T_LABELS}\")\n"
            "endif()\n")
        set_property(DIRECTORY APPEND PROPERTY TEST_INCLUDE_FILES "${labels_file}")
    endif()
endfunction()

# Whether this tree counts steps (support/steps.hpp). A count is the same on every system, and with
# a sanitizer or without: one tree's is enough.
set(ULSP_COUNT_STEPS OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND ULSP_SANITIZE STREQUAL "OFF")
    set(ULSP_COUNT_STEPS ON)
endif()

# Counts what `sources` of `library` (as its CMakeLists.txt names them) do in the suite `name`: it
# gets them compiled a second time, with a call at the start of each basic block. The suite's own
# copy is the one it calls, whether the library is shared or static; a source left out calls the
# library's, so name every one between the call and the loop that counts.
function(ulsp_count_steps name library)
    get_target_property(dir ${library} SOURCE_DIR)
    set(sources ${ARGN})
    list(TRANSFORM sources PREPEND "${dir}/" REGEX "^[^/]")
    set(counted ${name}_${library})
    add_library(${counted} OBJECT ${sources})
    target_include_directories(${counted} PRIVATE
        $<TARGET_PROPERTY:${library},INCLUDE_DIRECTORIES>)
    target_compile_definitions(${counted} PRIVATE
        $<TARGET_PROPERTY:${library},COMPILE_DEFINITIONS>)
    # -w: the library is where their warnings are errors.
    target_compile_options(${counted} PRIVATE -fsanitize-coverage=trace-pc -w)
    # clang-tidy runs once for each entry a file has.
    set_target_properties(${counted} PROPERTIES EXPORT_COMPILE_COMMANDS OFF)
    target_link_libraries(${name} PRIVATE ${counted})
endfunction()

add_subdirectory(graph-lite)
add_subdirectory(engine)
add_subdirectory(analysis)
add_subdirectory(plugins)
