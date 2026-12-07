# The built `ulsp` binary, end to end. Not gtest suites — the subject is the
# process: its stdout, its exit code, and that it exits by itself on EOF.
add_test(NAME engine_cli_smoke.version COMMAND ulsp --version)
set_tests_properties(engine_cli_smoke.version PROPERTIES
    PASS_REGULAR_EXPRESSION "^${PROJECT_VERSION}\n$"
    LABELS "unit")

foreach(protocol mcp lsp)
    add_test(NAME engine_cli_smoke.serve_${protocol}
        COMMAND ${CMAKE_COMMAND}
            -DULSP=$<TARGET_FILE:ulsp>
            -DPROTOCOL=${protocol}
            -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/smoke
            -P ${CMAKE_CURRENT_SOURCE_DIR}/serve_smoke.cmake)
    set_tests_properties(engine_cli_smoke.serve_${protocol} PROPERTIES LABELS "unit")
endforeach()

# The batch verbs in-process (plan 101 slice 14): goldens, envelopes, exit codes.
ulsp_add_test(engine_cli_verbs_test
    SOURCES cli_verbs_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_cli_verbs_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot"
    ULSP_CLI_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/golden")

# The argument parser is engine-private (engine/src/cli/); its test reaches in.
ulsp_add_test(engine_cli_args_test
    SOURCES args_test.cpp
    LINK    ulsp::index)
target_include_directories(engine_cli_args_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
