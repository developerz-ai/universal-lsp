# The built `ulsp` binary, end to end. Not gtest suites — the subject is the
# process: its stdout, its exit code, and that it exits by itself on EOF.
add_test(NAME engine_cli_smoke.version COMMAND ulsp --version)
set_tests_properties(engine_cli_smoke.version PROPERTIES
    PASS_REGULAR_EXPRESSION "^${PROJECT_VERSION}\n$"
    LABELS "unit")

# An argument outside every Windows code page: cmake/Utf8.manifest in the binary or not.
# Without it the process is handed a `?`.
add_test(NAME engine_cli_smoke.utf8 COMMAND ulsp status --root "${CMAKE_CURRENT_BINARY_DIR}/中")
set_tests_properties(engine_cli_smoke.utf8 PROPERTIES
    PASS_REGULAR_EXPRESSION "workspace '[^?]*' is not a directory"
    LABELS "unit")

# `ulsp serve` end to end: a C++ driver spawns the built binary — nothing
# else — so the test runs without a toolchain (`bin/qa sandbox`).
if(NOT WIN32)
    ulsp_add_test(engine_cli_smoke
        SOURCES serve_smoke_test.cpp
        LINK    ulsp::index)
    target_compile_definitions(engine_cli_smoke PRIVATE ULSP_BINARY="$<TARGET_FILE:ulsp>")
    add_dependencies(engine_cli_smoke ulsp)

    # Every `ulsp ...` command the README and the docs show is one the binary takes.
    ulsp_add_test(engine_doc_commands_test
        SOURCES doc_commands_test.cpp
        LINK    ulsp::index)
    target_compile_definitions(engine_doc_commands_test PRIVATE
        ULSP_BINARY="$<TARGET_FILE:ulsp>"
        ULSP_REPO_ROOT="${PROJECT_SOURCE_DIR}")
    add_dependencies(engine_doc_commands_test ulsp)
endif()

# The allocator's settings, on a copy of it that allocates for nobody.
ulsp_add_test(engine_cli_allocator_test
    SOURCES allocator_test.cpp ${PROJECT_SOURCE_DIR}/cli/allocator.cpp
    LINK    vendor::mimalloc)
target_include_directories(engine_cli_allocator_test PRIVATE ${PROJECT_SOURCE_DIR}/cli)

# The batch verbs in-process (plan 101 slice 14): goldens, envelopes, exit codes.
ulsp_add_test(engine_cli_verbs_test
    SOURCES cli_verbs_test.cpp cli_names_test.cpp cli_affected_test.cpp
        cli_affected_every_test.cpp cli_affected_large_test.cpp cli_affected_whole_test.cpp cli_impact_tests_test.cpp cli_unused_test.cpp
        cli_framework_runs_test.cpp cli_affected_implied_test.cpp
        cli_affected_named_test.cpp cli_diff_lines_test.cpp cli_gone_test.cpp cli_gone_left_test.cpp
        progress_line_test.cpp cli_affected_rails_test.cpp cli_affected_select_test.cpp
    LINK    ulsp::index)
target_include_directories(engine_cli_verbs_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_compile_definitions(engine_cli_verbs_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot"
    ULSP_CLI_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/golden")

# A question right after a write, and what a shell is told to run next.
ulsp_add_test(engine_cli_fresh_test
    SOURCES cli_fresh_test.cpp
    LINK    ulsp::index)
target_include_directories(engine_cli_fresh_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_compile_definitions(engine_cli_fresh_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot"
    ULSP_CLI_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/golden")

ulsp_add_test(engine_cli_path_test
    SOURCES cli_path_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_cli_path_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot"
    ULSP_CLI_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/golden")

# Exit codes by whose mistake it is, what a wrong value gets, a stdout that takes nothing.
ulsp_add_test(engine_cli_exit_test
    SOURCES cli_exit_test.cpp
    LINK    ulsp::index
    ISOLATED "its tests set the environment and the umask")
target_include_directories(engine_cli_exit_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_compile_definitions(engine_cli_exit_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot"
    ULSP_CLI_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/golden")

# What somebody new meets: a slip in a name, commands to paste, a language or a directory
# ulsp can do nothing with.
ulsp_add_test(engine_cli_first_minutes_test
    SOURCES cli_first_minutes_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_cli_first_minutes_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot"
    ULSP_CLI_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/golden")

# Which repository a command is about when nobody names one.
ulsp_add_test(engine_cli_root_test
    SOURCES cli_root_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_cli_root_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot"
    ULSP_CLI_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/golden")

# `ulsp doctor`, against a daemon and clients the test makes up.
ulsp_add_test(engine_cli_doctor_test
    SOURCES cli_doctor_test.cpp
    LINK    ulsp::index
    ISOLATED "its tests set environment variables")
target_compile_definitions(engine_cli_doctor_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot"
    ULSP_CLI_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/golden")

# The first command after an update: the index there is the version before's.
ulsp_add_test(engine_cli_update_test
    SOURCES cli_update_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_cli_update_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot"
    ULSP_CLI_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/golden")

# What the index leaves out by itself, in every command that could mislead without it.
ulsp_add_test(engine_cli_left_out_test
    SOURCES cli_left_out_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_cli_left_out_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot"
    ULSP_CLI_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/golden")

# Where a checkout without an index of its own starts, bare repositories included.
ulsp_add_test(engine_cli_worktree_test
    SOURCES cli_worktree_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_cli_worktree_test PRIVATE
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

# The command table and its parser, help and completions.
ulsp_add_test(engine_cli_command_test
    SOURCES command_test.cpp
    LINK    ulsp::engine)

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
