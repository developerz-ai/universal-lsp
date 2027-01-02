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
foreach(suite contract header_language locals navigation syntax positions incremental cancel multiroot offload order replay types type_imports starvation
        semantic_tokens keyword_lookahead diagnostics unfinished)
    ulsp_add_test(engine_lsp_${suite}_test
        SOURCES lsp_${suite}_test.cpp
        LINK    ulsp::index
        LABELS  concurrency)
    target_compile_definitions(engine_lsp_${suite}_test PRIVATE
        ULSP_POLYGLOT_FIXTURE="${_polyglot}"
        ULSP_LSP_SESSIONS="${CMAKE_CURRENT_SOURCE_DIR}/sessions"
        ULSP_LSP_LOCALS="${CMAKE_CURRENT_SOURCE_DIR}/locals")
endforeach()
target_sources(engine_lsp_locals_test PRIVATE
    lsp_label_rename_test.cpp lsp_local_rename_test.cpp lsp_type_constant_rename_test.cpp
    lsp_type_rename_test.cpp lsp_unsaved_labels_test.cpp)
target_sources(engine_lsp_navigation_test PRIVATE
    lsp_block_heads_test.cpp lsp_class_body_test.cpp lsp_code_lens_test.cpp lsp_completion_scope_test.cpp lsp_constructor_test.cpp
    lsp_file_rename_test.cpp lsp_fixed_name_test.cpp
    lsp_hidden_name_test.cpp lsp_rename_place_test.cpp lsp_hover_docs_test.cpp
    lsp_import_definition_test.cpp lsp_in_sight_test.cpp
    lsp_impact_test.cpp lsp_member_completion_test.cpp lsp_module_rename_test.cpp
    lsp_moved_definition_test.cpp
    lsp_never_saved_test.cpp lsp_out_of_step_test.cpp lsp_own_file_test.cpp
    lsp_pattern_definition_test.cpp lsp_plain_rename_test.cpp
    lsp_python_navigation_test.cpp lsp_python_star_test.cpp lsp_rename_symmetry_test.cpp
    lsp_same_name_test.cpp
    lsp_trusted_rename_test.cpp
    lsp_type_definition_test.cpp lsp_typescript_navigation_test.cpp lsp_unsaved_test.cpp
    lsp_unopened_file_test.cpp lsp_unreadable_test.cpp lsp_unsaved_aliases_test.cpp
    lsp_unsaved_declarations_test.cpp
    lsp_unsaved_edges_test.cpp lsp_unsaved_embedded_test.cpp lsp_unsaved_kin_test.cpp lsp_unsaved_members_test.cpp
    lsp_edited_shapes_test.cpp lsp_unsaved_matches_test.cpp
    lsp_unsaved_modules_test.cpp lsp_unsaved_objects_test.cpp
    lsp_unsaved_rename_test.cpp lsp_unsaved_taken_test.cpp
    lsp_workspace_edit_test.cpp lsp_workspace_symbol_test.cpp)
target_compile_definitions(engine_lsp_navigation_test PRIVATE
    ULSP_PLUGIN_SAMPLES="${PROJECT_SOURCE_DIR}/tests/plugins"
    ULSP_ANALYSIS_FIXTURES="${PROJECT_SOURCE_DIR}/tests/analysis/fixtures")
target_include_directories(engine_lsp_navigation_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_sources(engine_lsp_multiroot_test PRIVATE lsp_two_folders_test.cpp)
target_sources(engine_lsp_syntax_test PRIVATE lsp_kinds_test.cpp)
target_sources(engine_lsp_diagnostics_test PRIVATE lsp_pull_diagnostics_test.cpp)
target_sources(engine_lsp_order_test PRIVATE lsp_documents_test.cpp)
target_include_directories(engine_lsp_order_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_include_directories(engine_lsp_diagnostics_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_include_directories(engine_lsp_unfinished_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

# Hovers while this repository indexes in the background, on every core.
ulsp_add_test(engine_lsp_latency_test
    SOURCES lsp_latency_test.cpp
    LINK    ulsp::index
    LABELS  integration
    PROCESSORS 4)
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
