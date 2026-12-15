# Plugin system: Lua embedding, budgets, sandbox, schema, registry, lockfile
# (plan 101 slice 17).

set(_plugin_defs
    ULSP_PLUGIN_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
    ULSP_SOURCE_DIR="${PROJECT_SOURCE_DIR}")

ulsp_add_test(engine_plugin_budget_test
    SOURCES budget_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_plugin_sandbox_test
    SOURCES sandbox_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_plugin_schema_test
    SOURCES schema_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_plugin_schema_doc_test
    SOURCES schema_doc_test.cpp
    LINK    ulsp::engine)
target_compile_definitions(engine_plugin_schema_doc_test PRIVATE
    ULSP_SCHEMA_DOC="${PROJECT_SOURCE_DIR}/docs/plugins/schema.md")

ulsp_add_test(engine_plugin_manifest_test
    SOURCES manifest_test.cpp
    LINK    ulsp::engine)
target_compile_definitions(engine_plugin_manifest_test PRIVATE ${_plugin_defs})

ulsp_add_test(engine_plugin_registry_test
    SOURCES registry_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)
target_compile_definitions(engine_plugin_registry_test PRIVATE ${_plugin_defs})

ulsp_add_test(engine_plugin_lockfile_test
    SOURCES lockfile_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_plugin_store_test
    SOURCES store_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_plugin_tree_test
    SOURCES tree_test.cpp
    LINK    ulsp::engine)
