# The built `ulsp` binary, end to end. Not gtest suites — the subject is the
# process: its stdout, its exit code, and that it exits by itself on EOF.
add_test(NAME engine_cli_smoke.version COMMAND ulsp --version)
set_tests_properties(engine_cli_smoke.version PROPERTIES
    PASS_REGULAR_EXPRESSION "^${PROJECT_VERSION}\n$"
    LABELS "unit")

# `ulsp serve` end to end: a C++ driver spawns the built binary — nothing
# else — so the test runs without a toolchain (`bin/qa sandbox`).
if(NOT WIN32)
    ulsp_add_test(engine_cli_smoke
        SOURCES serve_smoke_test.cpp
        LINK    ulsp::index)
    target_compile_definitions(engine_cli_smoke PRIVATE ULSP_BINARY="$<TARGET_FILE:ulsp>")
    add_dependencies(engine_cli_smoke ulsp)
endif()

# The batch verbs in-process (plan 101 slice 14): goldens, envelopes, exit codes.
ulsp_add_test(engine_cli_verbs_test
    SOURCES cli_verbs_test.cpp
    LINK    ulsp::index)
target_include_directories(engine_cli_verbs_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_compile_definitions(engine_cli_verbs_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot"
    ULSP_CLI_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/golden")

# `ulsp cache ls|prune` and the automatic sweep.
ulsp_add_test(engine_cli_cache_test
    SOURCES cli_cache_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_cli_cache_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot"
    ULSP_CLI_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/golden")

# What `ulsp report` writes, part by part (docs/engine/crash-reports.md).
ulsp_add_test(engine_cli_report_test
    SOURCES report_test.cpp
    LINK    ulsp::index)
target_include_directories(engine_cli_report_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

# The argument parser is engine-private (engine/src/cli/); its test reaches in.
ulsp_add_test(engine_cli_args_test
    SOURCES args_test.cpp
    LINK    ulsp::index)
target_include_directories(engine_cli_args_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

# `ulsp hook pre-tool-use` (plan 101 slice 21): the pure pattern/hint half
# reaches into engine/src/cli/; the verb runs in-process like the others.
ulsp_add_test(engine_cli_hook_hint_test
    SOURCES hook_hint_test.cpp
    LINK    ulsp::index)
target_include_directories(engine_cli_hook_hint_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

ulsp_add_test(engine_cli_hook_test
    SOURCES cli_hook_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_cli_hook_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot"
    ULSP_CLI_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/golden")

# packaging/agents/ names only tools and verbs that exist.
ulsp_add_test(engine_agent_packs_test
    SOURCES agent_packs_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_agent_packs_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot"
    ULSP_CLI_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/golden"
    ULSP_AGENT_PACKS="${PROJECT_SOURCE_DIR}/packaging/agents")
target_include_directories(engine_agent_packs_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

# The agent power verbs (plan 101 slices 14 and 21): check-layers, trace,
# changes, sg --rules, map --mode unreferenced.
ulsp_add_test(engine_cli_agent_test
    SOURCES cli_agent_test.cpp
    LINK    ulsp::index)
target_include_directories(engine_cli_agent_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_compile_definitions(engine_cli_agent_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot"
    ULSP_CLI_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/golden")

# sg --rewrite: what it writes, skips, and refuses to start; sg --inside and the like.
ulsp_add_test(engine_cli_rewrite_test
    SOURCES cli_rewrite_test.cpp
    LINK    ulsp::index)
target_include_directories(engine_cli_rewrite_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_compile_definitions(engine_cli_rewrite_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot"
    ULSP_CLI_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/golden")

# docs/engine/cli.md's `## Examples` replayed against the polyglot fixture.
ulsp_add_test(engine_cli_doc_examples_test
    SOURCES doc_examples_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_cli_doc_examples_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot"
    ULSP_CLI_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/golden"
    ULSP_CLI_DOC="${PROJECT_SOURCE_DIR}/docs/engine/cli.md")
