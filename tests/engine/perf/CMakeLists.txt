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

ulsp_add_test(engine_import_allocations_test
    SOURCES import_allocations_test.cpp counted_alloc.cpp
    LINK    ulsp::analysis)

if(ULSP_COUNT_STEPS)
    ulsp_add_test(engine_steps_test
        SOURCES steps_test.cpp explore_steps_test.cpp long_file_steps_test.cpp name_steps_test.cpp
                walk_steps_test.cpp place_steps_test.cpp rust_steps_test.cpp lsp_steps_test.cpp
                move_steps_test.cpp kept_steps_test.cpp rename_steps_test.cpp
        LINK    ulsp::index)
    target_compile_definitions(engine_steps_test PRIVATE
        ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot")
    target_include_directories(engine_steps_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
    ulsp_count_steps(engine_steps_test ulsp_index)
    ulsp_count_steps(engine_steps_test ulsp_analysis)
    ulsp_count_steps(engine_steps_test vendor_tree_sitter)
    ulsp_add_test(engine_config_steps_test
        SOURCES config_steps_test.cpp
        LINK    ulsp::engine)
    ulsp_count_steps(engine_config_steps_test ulsp_engine)
endif()
