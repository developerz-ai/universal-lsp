ulsp_add_test(analysis_grammar_registry_test
    SOURCES grammar_registry_test.cpp
    LINK    ulsp::analysis)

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
    SOURCES resolve_test.cpp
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

ulsp_add_test(analysis_incremental_test
    SOURCES incremental_test.cpp
    LINK    ulsp::analysis)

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

# libFuzzer target: bytes x language id -> extract, no crash, bounded time.
# Clang only; configure with -DULSP_BUILD_FUZZ=ON (and ULSP_SANITIZE=address,undefined).
if(ULSP_BUILD_FUZZ)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "ULSP_BUILD_FUZZ needs clang (libFuzzer); CMAKE_CXX_COMPILER is "
            "${CMAKE_CXX_COMPILER_ID}. Configure with -DCMAKE_CXX_COMPILER=clang++.")
    endif()
    add_executable(fuzz_extract fuzz_extract.cpp)
    target_link_libraries(fuzz_extract PRIVATE ulsp::analysis ulsp_warnings ulsp_sanitizers)
    target_compile_options(fuzz_extract PRIVATE -fsanitize=fuzzer)
    target_link_options(fuzz_extract PRIVATE -fsanitize=fuzzer)
endif()
