add_library(analysis_astro_tag_cases OBJECT astro_tag_test.c)
get_target_property(_astro_scanner_dirs ts_grammar_astro_scanner INCLUDE_DIRECTORIES)
target_include_directories(analysis_astro_tag_cases SYSTEM PRIVATE ${_astro_scanner_dirs})
target_link_libraries(analysis_astro_tag_cases PRIVATE ulsp_warnings ulsp_sanitizers)
ulsp_add_test(analysis_grammar_registry_test
    SOURCES grammar_registry_test.cpp
    LINK    ulsp::analysis analysis_astro_tag_cases)

# The patched query.c against upstream's: two objects that only this suite links, each with
# its own names for what the file exports (query_analysis/query_names.h).
foreach(_build upstream patched)
    add_library(analysis_query_${_build} OBJECT query_analysis/query_build.c)
    target_compile_definitions(analysis_query_${_build} PRIVATE QUERY_BUILD=${_build}_)
    target_link_libraries(analysis_query_${_build} PRIVATE vendor::tree_sitter ulsp_warnings)
    # As the runtime is built (cmake/ThirdParty.cmake): at -O0 the suite compares for minutes.
    target_compile_options(analysis_query_${_build} PRIVATE
        $<$<AND:$<CONFIG:Debug>,$<NOT:$<C_COMPILER_ID:MSVC>>>:-O2>)
endforeach()
# Only the product's build is sanitized: upstream's is the reference, and the slow one.
target_link_libraries(analysis_query_patched PRIVATE ulsp_sanitizers)
target_include_directories(analysis_query_upstream SYSTEM PRIVATE ${TREE_SITTER_SRC})
target_include_directories(analysis_query_patched SYSTEM PRIVATE ${TREE_SITTER_PATCHED}
                                                                 ${TREE_SITTER_SRC})
ulsp_add_test(analysis_query_analysis_test
    SOURCES query_analysis/query_analysis_test.cpp
    LINK    ulsp::analysis analysis_query_upstream analysis_query_patched)
target_compile_definitions(analysis_query_analysis_test PRIVATE
    ULSP_PLUGIN_SAMPLES="${PROJECT_SOURCE_DIR}/tests/plugins")
# The configure step refuses a query.c the patch was not written for, and says what to do.
add_test(NAME analysis_query_patch_refuses_another_release
    COMMAND ${CMAKE_COMMAND} -DTREE_SITTER_SRC=${CMAKE_CURRENT_SOURCE_DIR}/query_analysis/other_release
            -DTREE_SITTER_PATCHED=${CMAKE_CURRENT_BINARY_DIR}/never_written
            -P ${PROJECT_SOURCE_DIR}/cmake/patches/tree-sitter-query.cmake)
set_tests_properties(analysis_query_patch_refuses_another_release PROPERTIES
    LABELS unit PASS_REGULAR_EXPRESSION "Fix:[ \n]+read what changed")

ulsp_add_test(analysis_file_facts_golden_test
    SOURCES file_facts_golden_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(analysis_file_facts_test
    SOURCES file_facts_test.cpp injections_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(analysis_bindings_test
    SOURCES bindings_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(analysis_parse_test
    SOURCES language_registry_test.cpp query_runner_test.cpp rules_from_plugin_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(analysis_symbol_key_test
    SOURCES symbol_key_test.cpp facts_cache_test.cpp skip_policy_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(analysis_resolve_golden_test
    SOURCES resolve_golden_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(analysis_resolve_test
    SOURCES resolve_test.cpp resolve_language_test.cpp resolve_cpp_include_test.cpp resolve_java_test.cpp resolve_cpp_namespace_review_test.cpp resolve_cpp_using_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(analysis_resolve_imports_test
    SOURCES resolve_imports_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(analysis_search_test
    SOURCES search_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(analysis_search_quality_test
    SOURCES search_quality_test.cpp
    LINK    ulsp::analysis)

foreach(_suite analysis_file_facts_golden_test analysis_symbol_key_test
        analysis_resolve_golden_test analysis_search_quality_test)
    target_compile_definitions(${_suite} PRIVATE
        ULSP_ANALYSIS_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
endforeach()

# Tier 3 (types/): the solver on hand-built constraints, and golden type
# dumps with provenance for the fixtures under types/fixtures/.
ulsp_add_test(analysis_types_solver_test
    SOURCES types/solver_test.cpp types/solver_conflict_test.cpp types/infer_test.cpp
            types/generics_test.cpp types/python_test.cpp types/diagnostics_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(analysis_types_golden_test
    SOURCES types/golden_test.cpp
    LINK    ulsp::analysis)
target_compile_definitions(analysis_types_golden_test PRIVATE
    ULSP_TYPES_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/types/fixtures")

# Receiver typing in resolution: golden edges for types/projects/, and the
# candidate -> certain gain over Tier 2 pinned (no certain edge lost).
ulsp_add_test(analysis_types_receiver_test
    SOURCES types/receiver_test.cpp
    LINK    ulsp::analysis)
target_compile_definitions(analysis_types_receiver_test PRIVATE
    ULSP_TYPES_PROJECTS="${CMAKE_CURRENT_SOURCE_DIR}/types/projects"
    ULSP_ANALYSIS_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")

# Tier 3's resolution gain on a checkout outside the repo (read-only). Not a
# ctest: build/release/tests/analysis/analysis_types_precision <root> <list>
add_executable(analysis_types_precision types/precision_main.cpp)
# precision.hpp reuses the suites' helpers, which include gtest.
target_link_libraries(analysis_types_precision PRIVATE ulsp::analysis GTest::gtest ulsp_warnings ulsp_sanitizers)

ulsp_add_test(analysis_incremental_test
    SOURCES incremental_test.cpp
    LINK    ulsp::analysis)

# Compiling queries on many workers at once: the tsan lane's subject.
ulsp_add_test(analysis_query_concurrency_test
    SOURCES query_concurrency_test.cpp
    LINK    ulsp::analysis
    LABELS  concurrency)

ulsp_add_test(analysis_cancellation_test
    SERIAL
    SOURCES cancellation_test.cpp
    LINK    ulsp::analysis
    LABELS  concurrency)

# Throughput of tags-only extraction, MB/s per core. Not a ctest: timing in a
# Debug or sanitizer build means nothing. Run from an optimised build:
#   build/<preset>/tests/analysis/analysis_extract_bench
add_executable(analysis_extract_bench extract_bench.cpp)
target_link_libraries(analysis_extract_bench PRIVATE ulsp::analysis ulsp_warnings ulsp_sanitizers)
target_compile_definitions(analysis_extract_bench PRIVATE
    ULSP_ANALYSIS_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")

# Search latency at 1M synthetic symbols (exact <= 0.5 ms, fuzzy p99 <= 5 ms).
# Not a ctest, for the same reason:
#   build/release/tests/analysis/analysis_search_bench [symbols]
add_executable(analysis_search_bench search_bench.cpp)
target_link_libraries(analysis_search_bench PRIVATE ulsp::analysis ulsp_warnings ulsp_sanitizers)

# libFuzzer targets: bytes x language id -> extract (fuzz_extract); random
# constraint sets and TS/Lua sources -> Tier 3 (fuzz_types). No crash, bounded time.
# Clang only; configure with -DULSP_BUILD_FUZZ=ON (and ULSP_SANITIZE=address,undefined).
if(ULSP_BUILD_FUZZ)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "ULSP_BUILD_FUZZ needs clang (libFuzzer); CMAKE_CXX_COMPILER is "
            "${CMAKE_CXX_COMPILER_ID}. Configure with -DCMAKE_CXX_COMPILER=clang++.")
    endif()
    add_executable(fuzz_extract fuzz_extract.cpp)
    add_executable(fuzz_types types/fuzz_types.cpp)
    foreach(_fuzz fuzz_extract fuzz_types)
        target_link_libraries(${_fuzz} PRIVATE ulsp::analysis ulsp_warnings ulsp_sanitizers)
        target_compile_options(${_fuzz} PRIVATE -fsanitize=fuzzer)
        target_link_options(${_fuzz} PRIVATE -fsanitize=fuzzer)
    endforeach()
endif()
