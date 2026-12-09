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
    # SERIAL: a wall-clock budget assertion; under a parallel ctest the scheduler
    # owns the measurement, so the suite runs with nothing beside it.
    # PROCESSORS n: the suite saturates n cores itself (a pool sized to every
    # core), so ctest counts n of its `-j` slots for it. On a 4-core CI runner
    # at -j4 that runs it alone; on a bigger box it still shares.
    cmake_parse_arguments(T "SERIAL" "PROCESSORS;GTEST_MAIN" "SOURCES;LINK;LABELS" ${ARGN})
    set(serial)
    if(T_SERIAL)
        set(serial RUN_SERIAL TRUE)
    endif()
    if(T_PROCESSORS)
        list(APPEND serial PROCESSORS ${T_PROCESSORS})
    endif()
    if(NOT T_GTEST_MAIN)
        set(T_GTEST_MAIN GTest::gtest_main)
    endif()
    add_executable(${name} ${T_SOURCES})
    target_link_libraries(${name} PRIVATE ${T_LINK} ${T_GTEST_MAIN} ulsp_warnings ulsp_sanitizers)
    # gtest.h is most of every suite's compile time, so it is parsed once: the
    # first suite precompiles it and the rest reuse that file. Only headers
    # gtest.h already pulls in are listed — a suite still names what it uses.
    # Do not reuse a PCH when the test framework uses a different STL ABI.
    set(pch_key "ULSP_TEST_PCH_OWNER_${T_GTEST_MAIN}")
    get_property(pch_owner GLOBAL PROPERTY "${pch_key}")
    if(pch_owner)
        target_precompile_headers(${name} REUSE_FROM ${pch_owner})
    else()
        target_precompile_headers(${name} PRIVATE
            "$<$<COMPILE_LANGUAGE:CXX>:<gtest/gtest.h$<ANGLE-R>>"
            "$<$<COMPILE_LANGUAGE:CXX>:<memory$<ANGLE-R>>"
            "$<$<COMPILE_LANGUAGE:CXX>:<string$<ANGLE-R>>"
            "$<$<COMPILE_LANGUAGE:CXX>:<vector$<ANGLE-R>>")
        ulsp_use_cached_pch(${name})
        # Clang embeds header mtimes by default. A cached PCH can be restored
        # after configure regenerates the same headers inside this build tree.
        if(CMAKE_CXX_COMPILER_ID MATCHES "Clang$" AND NOT MSVC)
            target_compile_options(${name} PRIVATE
                "$<$<COMPILE_LANGUAGE:CXX>:SHELL:-Xclang -fno-pch-timestamp>")
        endif()
        set_property(GLOBAL PROPERTY "${pch_key}" ${name})
    endif()
    gtest_discover_tests(${name}
        # Prefix ctest names with the suite name (graph_lite_store_test.Store…)
        # so scoped runs select by the subsystem prefixes in scripts/lib/affected.ts.
        TEST_PREFIX "${name}."
        PROPERTIES LABELS "unit" ${serial}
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
