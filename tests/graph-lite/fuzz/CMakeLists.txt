# libFuzzer targets for the persistence reader and the operations. Built only when ULSP_BUILD_FUZZ
# is ON, with Clang; configure with the sanitizers too:
#   cmake -S . -B build/fuzz -G Ninja -DCMAKE_C_COMPILER=clang \
#     -DCMAKE_CXX_COMPILER=clang++ -DULSP_BUILD_FUZZ=ON -DULSP_SANITIZE=address,undefined
#   build/fuzz/tests/graph-lite/fuzz/fuzz_load -max_total_time=60 \
#     tests/graph-lite/fuzz/corpus/fuzz_load
#
# The library is compiled again with coverage instrumentation: a fuzzer that
# cannot see inside the decoder is a random-input generator.
get_target_property(graph_lite_fuzz_sources graph-lite SOURCES)
# The version the library reports is said once, in graph-lite/CMakeLists.txt:
# a private rebuild of its sources takes the same definitions from the target.
get_target_property(graph_lite_version_definitions graph-lite COMPILE_DEFINITIONS)
list(FILTER graph_lite_version_definitions INCLUDE REGEX "^GRAPH_LITE_BINARY_VERSION_")
list(TRANSFORM graph_lite_fuzz_sources PREPEND "${CMAKE_SOURCE_DIR}/graph-lite/")
add_library(graph_lite_fuzz_library STATIC ${graph_lite_fuzz_sources})
target_include_directories(graph_lite_fuzz_library PUBLIC
    ${CMAKE_SOURCE_DIR}/graph-lite/include ${CMAKE_SOURCE_DIR}/graph-lite/src)
target_compile_definitions(graph_lite_fuzz_library PUBLIC GRAPH_LITE_BUILD PRIVATE
    ${graph_lite_version_definitions})
target_compile_options(graph_lite_fuzz_library PRIVATE -fsanitize=fuzzer-no-link)
target_link_libraries(graph_lite_fuzz_library PRIVATE graph_lite_xxhash ulsp_warnings
    ulsp_sanitizers)

foreach(target fuzz_load fuzz_roundtrip fuzz_ops)
    add_executable(${target} ${target}.cpp)
    target_compile_options(${target} PRIVATE -fsanitize=fuzzer)
    target_link_options(${target} PRIVATE -fsanitize=fuzzer)
    target_link_libraries(${target} PRIVATE graph_lite_fuzz_library ulsp_warnings
        ulsp_sanitizers)
    # Replays the checked-in seed corpus once: a regression test for every
    # input that ever mattered. Fuzzing proper is `-max_total_time=N`.
    add_test(NAME graph_lite_${target}_corpus
        COMMAND ${target} -runs=0 ${CMAKE_CURRENT_SOURCE_DIR}/corpus/${target})
    set_tests_properties(graph_lite_${target}_corpus PROPERTIES LABELS "fuzz")
endforeach()
