# The surface docs/engine/stability.md promises, recorded: the MCP tools, the command line.
# `bin/dev golden contract` takes in an addition; a break it refuses.
ulsp_add_test(engine_contract_test
    SOURCES contract_test.cpp recorded.cpp recorded_test.cpp
    LINK    ulsp::index
    LABELS  concurrency)
target_compile_definitions(engine_contract_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot"
    ULSP_CLI_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/golden"
    ULSP_CLI_DOC="${PROJECT_SOURCE_DIR}/docs/engine/cli.md"
    ULSP_STABILITY_DOC="${PROJECT_SOURCE_DIR}/docs/engine/stability.md")

# docs/engine/cli-json.md against the real `--json` answers.
ulsp_add_test(engine_contract_cli_json_test
    SOURCES cli_json_test.cpp json_page.cpp
    LINK    ulsp::index ulsp::daemon ulsp::install ulsp::update
    LABELS  concurrency)
target_include_directories(engine_contract_cli_json_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_compile_definitions(engine_contract_cli_json_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot"
    ULSP_CLI_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/golden"
    ULSP_PLUGIN_FIXTURES="${PROJECT_SOURCE_DIR}/tests/engine/plugin/fixtures"
    ULSP_CLI_JSON_DOC="${PROJECT_SOURCE_DIR}/docs/engine/cli-json.md")

# docs/engine/config.md: every environment variable and every key of ulsp.toml.
ulsp_add_test(engine_contract_settings_test
    SOURCES settings_test.cpp
    LINK    ulsp::index ulsp::daemon)
target_compile_definitions(engine_contract_settings_test PRIVATE
    ULSP_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
    ULSP_CONFIG_DOC="${PROJECT_SOURCE_DIR}/docs/engine/config.md")
