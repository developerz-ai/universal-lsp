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
