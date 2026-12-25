# What tools/list declares is what a call is checked against.
ulsp_add_test(engine_mcp_args_test
    SOURCES tool_args_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_mcp_server_test
    SOURCES mcp_server_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)

# The code tools (plan 101 slice 13) on the polyglot fixture, through a real
# McpServer. Goldens live in fixtures/ (ULSP_UPDATE_GOLDEN=1 rewrites them).
set(_polyglot "${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot")
set(_goldens "${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
foreach(suite guesses tools explore explore_order rank_lower conformance budget write write_guard type_rename qualified_rename zero memory agent federation next naming impact overrides paging dedup hostile root known_places unfinished call_sites framework_rename verdicts edit_extent struct_key_rename elixir_modules reopened)
    ulsp_add_test(engine_mcp_${suite}_test
        SOURCES mcp_${suite}_test.cpp
        LINK    ulsp::index
        LABELS  concurrency)
    target_compile_definitions(engine_mcp_${suite}_test PRIVATE
        ULSP_POLYGLOT_FIXTURE="${_polyglot}" ULSP_CLI_GOLDEN="${_goldens}")
endforeach()
target_include_directories(engine_mcp_write_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_include_directories(engine_mcp_budget_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

# ADR 0023 end to end: sessions built by the daemon's own front-end, so each
# call is queued under the workspace it names.
ulsp_add_test(engine_mcp_fairness_test
    SOURCES mcp_fairness_test.cpp
    LINK    ulsp::daemon
    LABELS  concurrency)
target_compile_definitions(engine_mcp_fairness_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${_polyglot}" ULSP_CLI_GOLDEN="${_goldens}")

# What a session starts by itself, before its first question.
ulsp_add_test(engine_mcp_update_test
    SOURCES mcp_update_test.cpp
    LINK    ulsp::daemon
    LABELS  concurrency)
target_compile_definitions(engine_mcp_update_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${_polyglot}" ULSP_CLI_GOLDEN="${_goldens}")

ulsp_add_test(engine_mcp_dz_format_test
    SOURCES dz_format_test.cpp
    LINK    ulsp::index
    LABELS  concurrency)
target_compile_definitions(engine_mcp_dz_format_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${_polyglot}" ULSP_CLI_GOLDEN="${_goldens}")

ulsp_add_test(engine_mcp_structural_test
    SOURCES structural_test.cpp
    LINK    ulsp::index)

# The built binary over stdio: `ulsp init`, then `ulsp serve --mcp --no-daemon`
# with scripted requests (explore, impact, a bad call), checked end to end.
add_test(NAME engine_mcp_stdio_e2e
    COMMAND ${CMAKE_COMMAND}
        -DULSP=$<TARGET_FILE:ulsp>
        -DFIXTURE=${_polyglot}
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/e2e
        -P ${CMAKE_CURRENT_SOURCE_DIR}/stdio_e2e.cmake)
set_tests_properties(engine_mcp_stdio_e2e PROPERTIES LABELS "integration")

# Tool latency on a real index (not a ctest: timing in a debug or sanitizer
# build means nothing). From an optimised build, after `ulsp init <root>`:
#   engine_mcp_bench <root> [iterations]
add_executable(engine_mcp_bench mcp_bench.cpp)
target_link_libraries(engine_mcp_bench PRIVATE ulsp::index ulsp_warnings ulsp_sanitizers)

# What the literal prefilter and the single parse per file buy (not a ctest):
#   engine_structural_bench <root> <lang> <ext> <pattern> [inside-rule] [rounds]
add_executable(engine_structural_bench structural_bench.cpp)
target_link_libraries(engine_structural_bench PRIVATE ulsp::index ulsp_warnings ulsp_sanitizers)
