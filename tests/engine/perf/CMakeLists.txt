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
