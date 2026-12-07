# Tests mirror the repo's internal boundaries, on purpose:
#   tests/graph-lite/  generic graph correctness + persistence fuzz/crash-consistency.
#                      Zero LSP vocabulary — the forcing function for API cleanliness.
#   tests/engine/      protocol-level + scheduling tests.
#   tests/plugins/     per-language golden-file tests: feed a plugin a sample file,
#                      assert the scope tree / highlights / diagnostics match.

# One helper so every suite is registered with CTest the same way. A suite added
# by hand is a suite that eventually stops being run.
function(ulsp_add_test name)
    cmake_parse_arguments(T "" "" "SOURCES;LINK" ${ARGN})
    add_executable(${name} ${T_SOURCES})
    target_link_libraries(${name} PRIVATE ${T_LINK} GTest::gtest_main ulsp_warnings ulsp_sanitizers)
    # gtest.h is most of every suite's compile time, so it is parsed once: the
    # first suite precompiles it and the rest reuse that file. Only headers
    # gtest.h already pulls in are listed — a suite still names what it uses.
    get_property(pch_owner GLOBAL PROPERTY ULSP_TEST_PCH_OWNER)
    if(pch_owner)
        target_precompile_headers(${name} REUSE_FROM ${pch_owner})
    else()
        target_precompile_headers(${name} PRIVATE
            "$<$<COMPILE_LANGUAGE:CXX>:<gtest/gtest.h$<ANGLE-R>>"
            "$<$<COMPILE_LANGUAGE:CXX>:<memory$<ANGLE-R>>"
            "$<$<COMPILE_LANGUAGE:CXX>:<string$<ANGLE-R>>"
            "$<$<COMPILE_LANGUAGE:CXX>:<vector$<ANGLE-R>>")
        set_property(GLOBAL PROPERTY ULSP_TEST_PCH_OWNER ${name})
    endif()
    gtest_discover_tests(${name}
        # Prefix ctest names with the suite name (graph_lite_store_test.Store…)
        # so scoped runs select by the subsystem prefixes in scripts/lib/affected.ts.
        TEST_PREFIX "${name}."
        PROPERTIES LABELS "unit"
        DISCOVERY_TIMEOUT 30)
endfunction()

add_subdirectory(graph-lite)
add_subdirectory(engine)
add_subdirectory(analysis)
add_subdirectory(plugins)
