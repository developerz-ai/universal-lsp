# Tests mirror the repo's internal boundaries, on purpose:
#   tests/graph-lite/  generic graph correctness + persistence fuzz/crash-consistency.
#                      Zero LSP vocabulary — the forcing function for API cleanliness.
#   tests/engine/      protocol-level + scheduling tests.
#   tests/plugins/     per-language golden-file tests: feed a plugin a sample file,
#                      assert the scope tree / highlights / diagnostics match.

# One helper so every suite is registered with CTest the same way. A suite added
# by hand is a suite that eventually stops being run.
function(ulsp_add_test name)
    # LABELS adds to "unit" — e.g. `concurrency`, the suites the tsan lane runs.
    cmake_parse_arguments(T "" "" "SOURCES;LINK;LABELS" ${ARGN})
    add_executable(${name} ${T_SOURCES})
    target_link_libraries(${name} PRIVATE ${T_LINK} GTest::gtest_main ulsp_warnings ulsp_sanitizers)
    gtest_discover_tests(${name}
        # Prefix ctest names with the suite name (graph_lite_store_test.Store…)
        # so scoped runs select by the subsystem prefixes in scripts/lib/affected.ts.
        TEST_PREFIX "${name}."
        PROPERTIES LABELS "unit"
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

add_subdirectory(graph-lite)
add_subdirectory(engine)
add_subdirectory(analysis)
add_subdirectory(plugins)
