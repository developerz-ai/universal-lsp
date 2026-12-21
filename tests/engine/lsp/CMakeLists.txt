ulsp_add_test(engine_lsp_server_test
    SOURCES lsp_server_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)

ulsp_add_test(engine_lsp_uri_test
    SOURCES uri_test.cpp
    LINK    ulsp::engine)

# The index backend end to end (plan 101 slice 15) on the polyglot fixture,
# through a real LspServer and dispatcher.
set(_polyglot "${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot")
foreach(suite header_language navigation syntax positions incremental cancel multiroot offload replay types type_imports starvation
        semantic_tokens keyword_lookahead)
    ulsp_add_test(engine_lsp_${suite}_test
        SOURCES lsp_${suite}_test.cpp
        LINK    ulsp::index
        LABELS  concurrency)
    target_compile_definitions(engine_lsp_${suite}_test PRIVATE
        ULSP_POLYGLOT_FIXTURE="${_polyglot}"
        ULSP_LSP_SESSIONS="${CMAKE_CURRENT_SOURCE_DIR}/sessions")
endforeach()
target_sources(engine_lsp_navigation_test PRIVATE
    lsp_completion_scope_test.cpp lsp_python_navigation_test.cpp lsp_type_definition_test.cpp
    lsp_typescript_navigation_test.cpp)

# Hover latency while this repository indexes in the background (spec §6.4:
# the interactive pool is not starved by the background one).
ulsp_add_test(engine_lsp_latency_test
    SOURCES lsp_latency_test.cpp
    LINK    ulsp::index
    LABELS  integration
    # Wall-clock p99 budget: ctest must run it alone (tests/CMakeLists.txt).
    SERIAL)
target_compile_definitions(engine_lsp_latency_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${_polyglot}"
    ULSP_REPO_ROOT="${PROJECT_SOURCE_DIR}")

# An installed plugin end to end (issue #357): installed by `ulsp plugin
# install`'s code from a fake forge, served through a real LSP session, and
# followed when ulsp.lock changes under it.
ulsp_add_test(engine_lsp_installed_plugin_test
    SOURCES lsp_installed_plugin_test.cpp
    LINK    ulsp::index ulsp::install ulsp::update vendor::mbedtls vendor::monocypher vendor::tinf
    LABELS  concurrency)
target_compile_definitions(engine_lsp_installed_plugin_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${_polyglot}"
    ULSP_PLUGIN_FIXTURES="${PROJECT_SOURCE_DIR}/tests/engine/plugin/fixtures")
target_include_directories(engine_lsp_installed_plugin_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
