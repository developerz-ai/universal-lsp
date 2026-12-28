# The micro benches behind the instruction-count PR gate (plan 101 slice 23,
# docs/engine/performance.md §Gates). The bench binary is what
# scripts/perf/micro.ts runs under callgrind; the test pins that every kernel
# is deterministic, which is what makes its counts a gate at all.
add_library(ulsp_micro_kernels STATIC micro_kernels.cpp)
target_link_libraries(ulsp_micro_kernels PUBLIC ulsp::engine ulsp::analysis
    PRIVATE ulsp_warnings ulsp_sanitizers)

add_executable(engine_micro_bench micro_bench.cpp counted_alloc.cpp)
target_link_libraries(engine_micro_bench PRIVATE ulsp_micro_kernels ulsp_warnings ulsp_sanitizers)

ulsp_add_test(engine_micro_kernels_test
    SOURCES micro_kernels_test.cpp counted_alloc.cpp
    LINK    ulsp_micro_kernels)

if(ULSP_COUNT_STEPS)
    ulsp_add_test(engine_steps_test
        SOURCES steps_test.cpp explore_steps_test.cpp name_steps_test.cpp walk_steps_test.cpp
                place_steps_test.cpp
        LINK    ulsp::index)
    target_compile_definitions(engine_steps_test PRIVATE
        ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot")
    target_include_directories(engine_steps_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
    ulsp_count_steps(engine_steps_test ulsp_index src/index/symbol_diff.cpp src/lsp/highlight.cpp
        src/cache/facts_codec.cpp src/index/file_record.cpp
        src/index/affected.cpp src/index/affected_walk.cpp src/index/given_tests.cpp
        src/index/named_programs.cpp src/index/asked_name.cpp src/index/asked_words.cpp src/index/callers.cpp
        src/index/impact.cpp src/index/name_pages.cpp src/index/name_proven.cpp
        src/index/scan_misses.cpp src/index/scan_progress.cpp src/index/accessor_uses.cpp
        src/index/name_family.cpp src/index/name_handed_on.cpp
        src/index/name_places.cpp src/index/name_subject.cpp src/index/name_types.cpp
        src/index/file_judge.cpp src/index/made_by_name.cpp src/index/name_uses.cpp src/index/scanned_files.cpp src/index/name_verdict.cpp src/index/name_imported.cpp src/index/open_uses.cpp
        src/index/override_uses.cpp src/index/program_starts.cpp src/index/query_graph.cpp
        src/index/reference_sites.cpp src/index/same_name.cpp src/index/site_meanings.cpp
        src/index/sure_tests.cpp
        src/index/symbol_parts.cpp src/index/name_answers.cpp src/index/name_syntax.cpp src/index/read_places.cpp
        src/index/syntax_answers.cpp src/index/syntax_text.cpp src/index/test_evidence.cpp
        src/index/through_bases.cpp
        src/index/test_files.cpp src/index/trace.cpp src/index/handed_out.cpp
        src/index/module_objects.cpp src/index/name_exports.cpp src/index/use_lines.cpp
        src/index/whole_sets.cpp src/index/workspace_words.cpp src/index/index_layout.cpp src/mcp/tools/explore_blast.cpp
        src/mcp/tools/explore_sites.cpp)
    ulsp_count_steps(engine_steps_test ulsp_analysis
        src/parse/injections.cpp src/parse/local_captures.cpp src/parse/locals.cpp
        src/parse/parser_pool.cpp src/parse/query_runner.cpp)
    get_target_property(_tree_sitter vendor_tree_sitter SOURCES)
    ulsp_count_steps(engine_steps_test vendor_tree_sitter ${_tree_sitter})
endif()
