add_library(analysis_astro_tag_cases OBJECT astro_tag_test.c)
get_target_property(_astro_scanner_dirs ts_grammar_astro_scanner INCLUDE_DIRECTORIES)
target_include_directories(analysis_astro_tag_cases SYSTEM PRIVATE ${_astro_scanner_dirs})
target_link_libraries(analysis_astro_tag_cases PRIVATE ulsp_warnings ulsp_sanitizers)
ulsp_add_test(analysis_grammar_registry_test
    SOURCES grammar_registry_test.cpp
    LINK    ulsp::analysis analysis_astro_tag_cases)

# The patched query.c against upstream's: two objects that only this suite links, each with
# its own names for what the file exports (query_analysis/query_names.h).
foreach(_build upstream patched)
    add_library(analysis_query_${_build} OBJECT query_analysis/query_build.c)
    target_compile_definitions(analysis_query_${_build} PRIVATE QUERY_BUILD=${_build}_)
    target_link_libraries(analysis_query_${_build} PRIVATE vendor::tree_sitter ulsp_warnings)
    # As the runtime is built (cmake/ThirdParty.cmake): at -O0 the suite compares for minutes.
    target_compile_options(analysis_query_${_build} PRIVATE
        $<$<AND:$<CONFIG:Debug>,$<NOT:$<C_COMPILER_ID:MSVC>>>:-O2>)
endforeach()
# Only the product's build is sanitized: upstream's is the reference, and the slow one.
target_link_libraries(analysis_query_patched PRIVATE ulsp_sanitizers)
target_include_directories(analysis_query_upstream SYSTEM PRIVATE ${TREE_SITTER_SRC})
target_include_directories(analysis_query_patched SYSTEM PRIVATE ${TREE_SITTER_PATCHED}
                                                                 ${TREE_SITTER_SRC})
ulsp_add_test(analysis_query_analysis_test
    LISTED_CASES
    SOURCES query_analysis/query_analysis_test.cpp query_analysis/analyzed_queries_test.cpp
    LINK    ulsp::analysis analysis_query_upstream analysis_query_patched)
target_include_directories(analysis_query_analysis_test PRIVATE ${PROJECT_SOURCE_DIR}/analysis/src)
target_compile_definitions(analysis_query_analysis_test PRIVATE
    ULSP_PLUGIN_SAMPLES="${PROJECT_SOURCE_DIR}/tests/plugins")
# The configure step refuses a query.c the patch was not written for, and says what to do.
add_test(NAME analysis_query_patch_refuses_another_release
    COMMAND ${CMAKE_COMMAND} -DPATCH=${PROJECT_SOURCE_DIR}/cmake/patches/tree-sitter-query.cmake
            -DOUT=${CMAKE_CURRENT_BINARY_DIR}/never_written
            -P ${CMAKE_CURRENT_SOURCE_DIR}/query_analysis/refuses_another_release.cmake)
set_tests_properties(analysis_query_patch_refuses_another_release PROPERTIES LABELS unit)

# A cross build that could not run ulsp_language_table stops at configure, and says why.
add_test(NAME analysis_cross_build_needs_an_emulator
    COMMAND ${CMAKE_COMMAND} -DGUARD=${PROJECT_SOURCE_DIR}/cmake/CrossBuild.cmake
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cross_build_needs_an_emulator.cmake)
set_tests_properties(analysis_cross_build_needs_an_emulator PROPERTIES LABELS unit)

ulsp_add_test(analysis_file_facts_golden_test
    LISTED_CASES
    SOURCES file_facts_golden_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(analysis_file_facts_test
    SOURCES file_facts_test.cpp go_capitals_test.cpp written_types_test.cpp code_spans_test.cpp injections_test.cpp
            nested_spans_test.cpp signatures_test.cpp half_typed_script_test.cpp test_titles_test.cpp
            python_names_test.cpp quoted_types_test.cpp
    LINK    ulsp::analysis)

# Ordinary Swift compiler-directive inputs at the scanner's keyword boundary.
ulsp_add_test(analysis_swift_directive_test
    SOURCES swift_directive_test.cpp
    LINK    ulsp::analysis)

# What a scanner keeps from one token to the next stays in the room it is given.
ulsp_add_test(analysis_scanner_state_test
    SOURCES scanner_state_test.cpp
    LINK    ulsp::analysis)

# The Python scanner's comment-run patch: upstream's trees, linear lookahead.
ulsp_add_test(analysis_python_comment_run_test
    SOURCES python_comment_run_test.cpp
    LINK    ulsp::analysis)
target_compile_definitions(analysis_python_comment_run_test PRIVATE
    ULSP_ANALYSIS_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")

ulsp_add_test(analysis_bindings_test
    SOURCES bindings_test.cpp cpp_access_test.cpp cpp_not_functions_test.cpp
            implicit_definitions_test.cpp entry_points_test.cpp destructured_modules_test.cpp
            julia_definitions_test.cpp sql_names_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(analysis_parse_test
    LISTED_CASES
    SOURCES header_language_test.cpp prefix_macros_test.cpp c_auto_test.cpp enum_macros_test.cpp go_new_test.cpp ts_unread_test.cpp language_registry_test.cpp query_runner_test.cpp rules_from_plugin_test.cpp
    LINK    ulsp::analysis)

# Installed plugins as a workspace's languages (ADR 0018 amendment): their own ids,
# type rules and callbacks; the official languages' cache keys unmoved.
ulsp_add_test(analysis_plugin_languages_test
    SOURCES plugin_languages_test.cpp
    LINK    ulsp::analysis)
target_compile_definitions(analysis_plugin_languages_test PRIVATE
    ULSP_PLUGIN_FIXTURES="${PROJECT_SOURCE_DIR}/tests/engine/plugin/fixtures"
    ULSP_PLUGIN_EXAMPLES="${PROJECT_SOURCE_DIR}/docs/plugins/examples")

ulsp_add_test(analysis_symbol_key_test
    SOURCES symbol_key_test.cpp facts_cache_test.cpp skip_policy_test.cpp string_pool_test.cpp
    LINK    ulsp::analysis)

# The items a Rust macro is given: as facts, and resolved.
ulsp_add_test(analysis_rust_given_items_test
    SOURCES rust_given_items_test.cpp resolve_rust_given_items_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(analysis_rust_taken_test
    SOURCES rust_taken_test.cpp rust_links_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(analysis_resolve_golden_test
    LISTED_CASES
    SOURCES resolve_golden_test.cpp
    LINK    ulsp::analysis)

# Random edits, the updated graph against a fresh one: guards invalidation.
ulsp_add_test(analysis_random_saves_test
    LISTED_CASES
    SOURCES random_saves_test.cpp save_equivalence_test.cpp
    LINK    ulsp::analysis)
target_compile_definitions(analysis_random_saves_test PRIVATE
    ULSP_ANALYSIS_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")

# What one change reads of a workspace a cache saved.
ulsp_add_test(analysis_saved_files_test
    SOURCES saved_files_test.cpp
    LINK    ulsp::analysis)

# The samples of every official plugin, saved and changed.
ulsp_add_test(analysis_plugin_saves_test
    LISTED_CASES
    SOURCES plugin_saves_test.cpp
    LINK    ulsp::analysis)
target_compile_definitions(analysis_plugin_saves_test PRIVATE
    ULSP_PLUGIN_SAMPLES="${PROJECT_SOURCE_DIR}/tests/plugins")

# The same of names that half of a repository defines, and what an edit of one costs.
ulsp_add_test(analysis_crowded_names_test
    LISTED_CASES
    SOURCES crowded_names_test.cpp crowded_members_test.cpp
    LINK    ulsp::analysis)

# What it once found, a row each.
ulsp_add_test(analysis_invalidation_test
    LISTED_CASES
    SOURCES invalidation_test.cpp build_file_saves_test.cpp resolve_kotlin_saves_test.cpp
            resolve_python_saves_test.cpp resolve_python_circles_test.cpp
            resolve_exports_saves_test.cpp shown_saves_test.cpp asked_saves_test.cpp
            awaited_files_saves_test.cpp
    LINK    ulsp::analysis)

# Who sees the names that a class of Python binds in its body.
ulsp_add_test(analysis_python_class_scopes_test
    LISTED_CASES
    SOURCES resolve_python_class_scopes_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(analysis_routes_test
    SOURCES routes_test.cpp routes_edges_test.cpp routes_forms_test.cpp route_patterns_test.cpp
            rails_routes_test.cpp routes_reads_test.cpp routes_frameworks_test.cpp
            routes_more_test.cpp
    LINK    ulsp::analysis)

# What a file's routes may cost: it reads the process's memory (PLATFORM_SUITES).
ulsp_add_test(analysis_routes_budget_test
    SOURCES routes_budget_test.cpp
    LINK    ulsp::analysis
    ISOLATED "a test asks for the most memory its process has held")

ulsp_add_test(analysis_resolve_test
    SOURCES resolve_test.cpp closed_sets_test.cpp resolve_language_test.cpp resolve_java_test.cpp resolve_cpp_namespace_review_test.cpp
            resolve_cpp_using_test.cpp resolve_cpp_using_extra_test.cpp resolve_cpp_lookup_test.cpp
            resolve_cpp_overloads_test.cpp resolve_cpp_entity_test.cpp
            resolve_cpp_class_names_test.cpp resolve_cpp_classes_test.cpp
            resolve_cpp_opened_test.cpp resolve_cpp_heads_test.cpp
            resolve_cpp_aliases_test.cpp resolve_cpp_associated_test.cpp
            resolve_cpp_doubt_test.cpp resolve_cpp_visits_test.cpp
            resolve_cpp_includes_test.cpp resolve_cpp_scopes_test.cpp resolve_inheritance_test.cpp
            resolve_c_uses_test.cpp resolve_c_receivers_test.cpp resolve_c_doubt_test.cpp
            resolve_c_misread_test.cpp resolve_c_open_parameters_test.cpp
            resolve_macro_arguments_test.cpp
            resolve_cpp_uses_test.cpp resolve_candidate_reads_test.cpp
            resolve_unseen_names_test.cpp resolve_snippets_test.cpp resolve_templates_test.cpp scss_grammar_test.cpp
            import_edges_test.cpp import_files_test.cpp
            resolve_quoted_programs_test.cpp resolve_lua_modules_test.cpp
            resolve_type_counts_test.cpp resolve_cpp_value_names_test.cpp
            resolve_rust_test.cpp capture_vocabulary_test.cpp
            resolve_rust_uses_test.cpp resolve_rust_items_test.cpp import_scopes_test.cpp
            resolve_rust_doubt_test.cpp resolve_rust_built_test.cpp resolve_kotlin_library_test.cpp
            resolve_rust_crates_test.cpp resolve_rust_starts_test.cpp resolve_rust_escaped_test.cpp resolve_inherited_scopes_test.cpp resolve_php_magic_test.cpp resolve_namesake_classes_test.cpp resolve_overloads_give_test.cpp resolve_base_order_test.cpp resolve_rust_reads_test.cpp resolve_rust_locals_test.cpp
            resolve_rust_macros_test.cpp resolve_rust_moved_test.cpp cargo_crates_test.cpp toml_test.cpp
            resolve_binding_regions_test.cpp resolve_ruby_methods_test.cpp ruby_names_test.cpp
            resolve_ruby_built_on_test.cpp resolve_ruby_constants_test.cpp
            resolve_ruby_examples_test.cpp resolve_ruby_sides_test.cpp
            resolve_ruby_autoload_test.cpp resolve_ruby_rooted_test.cpp
            resolve_ruby_associations_test.cpp resolve_ruby_actions_test.cpp
            resolve_ruby_factories_test.cpp resolve_ruby_delegates_test.cpp
            proven_refs_test.cpp
            resolve_framework_runs_test.cpp
            resolve_test_names_test.cpp
            resolve_inherited_test.cpp resolve_member_sides_test.cpp
            resolve_rust_inherent_test.cpp resolve_python_super_test.cpp resolve_overrides_test.cpp
            resolve_go_overrides_test.cpp
            resolve_swift_test.cpp resolve_swift_targets_test.cpp resolve_csharp_test.cpp
            resolve_csharp_records_test.cpp resolve_csharp_attributes_test.cpp
            resolve_member_access_test.cpp
            resolve_swift_values_test.cpp resolve_swift_labels_test.cpp
            resolve_saves_test.cpp resolve_local_uses_test.cpp resolve_reads_test.cpp
            resolve_reads_more_test.cpp resolve_module_types_test.cpp resolve_files_as_types_test.cpp
            resolve_own_initializer_test.cpp
            resolve_ruby_mixins_test.cpp locals_test.cpp
            resolve_implicit_self_test.cpp resolve_elixir_structs_test.cpp
            resolve_elixir_modules_test.cpp resolve_function_arity_test.cpp
            resolve_ruby_dsl_test.cpp resolve_mixin_overrides_test.cpp
            resolve_python_outside_test.cpp
            language_names_test.cpp known_limits_test.cpp resolve_member_or_else_test.cpp
            scoped_rows_test.cpp import_bindings_test.cpp several_modules_test.cpp
            two_colons_test.cpp calls_elsewhere_test.cpp
            resolve_type_parameters_test.cpp resolve_kotlin_extensions_test.cpp
            resolve_kotlin_receivers_test.cpp resolve_kotlin_source_sets_test.cpp
            resolve_extension_methods_test.cpp resolve_extension_candidates_test.cpp
            csharp_projects_test.cpp resolve_csharp_projects_test.cpp
            resolve_csharp_kin_test.cpp
            csharp_project_updates_test.cpp csharp_using_items_test.cpp
            resolve_cpp_receivers_test.cpp resolve_cpp_receiver_doubt_test.cpp
            resolve_kinds_test.cpp resolve_limits_test.cpp resolve_constructors_test.cpp
            resolve_overloads_test.cpp resolve_scala_test.cpp
            resolve_constructor_names_test.cpp resolve_package_paths_test.cpp
            package_targets_test.cpp
            resolve_package_exports_test.cpp resolve_block_items_test.cpp
            resolve_block_heads_test.cpp
            resolve_shared_packages_test.cpp shared_packages_declared_test.cpp
            resolve_file_names_test.cpp
            resolve_imported_chains_test.cpp resolve_imported_values_test.cpp
            resolve_meanings_test.cpp resolve_type_guards_test.cpp
            resolve_declared_constants_test.cpp
            resolve_literals_test.cpp resolve_loaded_modules_test.cpp
            resolve_nested_types_test.cpp resolve_written_types_test.cpp
            resolve_callable_fields_test.cpp
            resolve_getters_test.cpp ambient_modules_test.cpp resolve_destructured_test.cpp
            resolve_callbacks_test.cpp resolve_types_in_place_test.cpp resolve_global_types_test.cpp
            resolve_this_types_test.cpp resolve_flows_test.cpp resolve_own_methods_test.cpp
            members_apart_test.cpp resolve_kept_types_test.cpp
            resolve_signatures_test.cpp
            resolve_hidden_functions_test.cpp
            resolve_call_results_test.cpp
            resolve_alias_members_test.cpp resolve_library_types_test.cpp
            resolve_loop_elements_test.cpp resolve_callable_references_test.cpp
            resolve_go_values_test.cpp
            resolve_passed_over_test.cpp
            resolve_rust_aliases_test.cpp resolve_python_attributes_test.cpp
            resolve_python_uses_test.cpp resolve_python_instances_test.cpp
            resolve_python_bound_test.cpp resolve_python_values_test.cpp
            resolve_python_lists_test.cpp resolve_python_annotations_test.cpp
            resolve_python_arms_test.cpp resolve_python_cls_test.cpp
            resolve_python_quoted_test.cpp
            resolve_decorators_test.cpp resolve_python_roots_test.cpp
            resolve_go_conversions_test.cpp
            resolve_python_given_test.cpp
            resolve_test_fixtures_test.cpp resolve_provided_test.cpp
    LINK    ulsp::analysis)

# Every object of the library in one link: a second definition of any function
# is a link error here, where an archive would silently pick one. A shared library
# is that link by itself.
if(NOT BUILD_SHARED_LIBS)
    add_executable(analysis_one_definition_test one_definition_main.cpp)
    target_link_libraries(analysis_one_definition_test PRIVATE
        "$<LINK_LIBRARY:WHOLE_ARCHIVE,ulsp_analysis>" ulsp_warnings ulsp_sanitizers)
    add_test(NAME analysis_one_definition COMMAND analysis_one_definition_test)
endif()

# Release rehearsal. Keep the cases discovered individually for the normal test gate.
# A bare CTest command belongs to shard 1. Give it a default build output whose
# dependencies keep every launched binary in that shard's build, even on --platform.
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/save_equivalence.ready"
    COMMAND ${CMAKE_COMMAND} -E touch "${CMAKE_CURRENT_BINARY_DIR}/save_equivalence.ready"
    DEPENDS analysis_random_saves_test analysis_resolve_test
            engine_one_change_test engine_symbol_spec_test)
add_custom_target(save_equivalence_binaries ALL
    DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/save_equivalence.ready")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/save_equivalence.cmake" [=[
set(RANDOM_cases VersionedHeadSeeds LegacySeed)
set(RESOLVE_cases KotlinExpectOrderAndSave CppTypedMemberWriters PhpTraitUsersCrossTheCap MinimalReplay)
set(SAVE_cases CrossFileDefinitionHead)
set(USES_cases PhpTraitQueryDoesNotCountAPrefix)
foreach(component RANDOM RESOLVE SAVE USES)
  list(TRANSFORM ${component}_cases PREPEND "SaveEquivalence." OUTPUT_VARIABLE cases)
  list(JOIN cases ":" filter)
  execute_process(COMMAND "${${component}}" --gtest_color=no "--gtest_filter=${filter}"
                  RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE errors)
  message("${output}${errors}")
  if(NOT result STREQUAL "0")
    message(FATAL_ERROR "Save equivalence binary ${component} exited with ${result}")
  endif()
  foreach(case IN LISTS ${component}_cases)
    set(full_case "SaveEquivalence\\.${case}")
    if(output MATCHES "(^|\n)\\[ +SKIPPED +\\] ${full_case} [(]")
      message(FATAL_ERROR "Save equivalence case ${component}/${case} was skipped")
    elseif(NOT output MATCHES "(^|\n)\\[ +RUN +\\] ${full_case}(\r?\n|$)")
      message(FATAL_ERROR "Save equivalence case ${component}/${case} did not run")
    elseif(NOT output MATCHES "(^|\n)\\[ +OK +\\] ${full_case} [(]")
      message(FATAL_ERROR "Save equivalence case ${component}/${case} did not pass")
    endif()
  endforeach()
  list(LENGTH cases count)
  if(NOT output MATCHES "(^|\n)\\[ +PASSED +\\] ${count} tests?\\.(\r?\n|$)")
    message(FATAL_ERROR "Save equivalence binary ${component} did not pass ${count} cases")
  endif()
endforeach()
]=])
add_test(NAME ulsp_18_save_equivalence
    COMMAND ${CMAKE_COMMAND}
        -DRANDOM=$<TARGET_FILE:analysis_random_saves_test>
        -DRESOLVE=$<TARGET_FILE:analysis_resolve_test>
        -DSAVE=$<TARGET_FILE:engine_one_change_test>
        -DUSES=$<TARGET_FILE:engine_symbol_spec_test>
        -P "${CMAKE_CURRENT_BINARY_DIR}/save_equivalence.cmake")

ulsp_add_test(analysis_declaration_order_test
    LISTED_CASES
    SOURCES declaration_order_test.cpp
    LINK    ulsp::analysis)
target_compile_definitions(analysis_declaration_order_test PRIVATE
    ULSP_ANALYSIS_TESTS="${CMAKE_CURRENT_SOURCE_DIR}"
    ULSP_PLUGIN_SAMPLES="${PROJECT_SOURCE_DIR}/tests/plugins")

# The same files in two orders: guards who is asked first of several.
ulsp_add_test(analysis_load_order_test
    SOURCES load_order_test.cpp
    LINK    ulsp::analysis)
target_compile_definitions(analysis_load_order_test PRIVATE
    ULSP_ANALYSIS_TESTS="${CMAKE_CURRENT_SOURCE_DIR}")

ulsp_add_test(analysis_resolve_imports_test
    SOURCES resolve_imports_test.cpp resolve_go_imports_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(analysis_doc_comments_test
    SOURCES doc_comments_test.cpp xml_doc_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(analysis_def_extents_test
    SOURCES def_extents_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(analysis_packed_edges_test
    SOURCES packed_edges_test.cpp short_list_test.cpp table_reads_test.cpp
    LINK    ulsp::analysis)
target_include_directories(analysis_packed_edges_test PRIVATE ${PROJECT_SOURCE_DIR}/analysis/src)

ulsp_add_test(analysis_code_words_test
    SOURCES code_words_test.cpp prose_test.cpp format_names_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(analysis_search_test
    SOURCES search_test.cpp search_question_test.cpp search_evidence_test.cpp search_only_test.cpp
            search_order_test.cpp symbol_path_test.cpp query_parse_test.cpp near_names_test.cpp
            operator_names_test.cpp search_operator_test.cpp
    LINK    ulsp::analysis)
target_include_directories(analysis_search_test PRIVATE ${PROJECT_SOURCE_DIR}/analysis/src)

ulsp_add_test(analysis_search_load_test
    SOURCES search_load_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(analysis_search_versions_test
    SOURCES search_versions_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(analysis_search_quality_test
    SOURCES search_quality_test.cpp
    LINK    ulsp::analysis)

foreach(_suite analysis_file_facts_golden_test analysis_symbol_key_test
        analysis_resolve_golden_test analysis_search_quality_test)
    target_compile_definitions(${_suite} PRIVATE
        ULSP_ANALYSIS_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
endforeach()

# Tier 3 (types/): the solver on hand-built constraints, and golden type
# dumps with provenance for the fixtures under types/fixtures/.
ulsp_add_test(analysis_types_solver_test
    SOURCES types/solver_test.cpp types/solver_conflict_test.cpp types/infer_test.cpp
            types/generics_test.cpp types/python_test.cpp types/diagnostics_test.cpp
            types/go_test.cpp types/java_test.cpp types/rust_test.cpp types/ruby_test.cpp
            types/csharp_test.cpp types/kotlin_test.cpp types/php_test.cpp types/swift_test.cpp
            types/c_test.cpp types/javascript_test.cpp types/hover_test.cpp
            types/proof_test.cpp types/paths_test.cpp types/parameters_test.cpp
            types/extensions_test.cpp types/scaling_test.cpp types/wakeup_test.cpp
            types/builtin_rules_test.cpp types/rule_index_test.cpp types_inference_test.cpp
    LINK    ulsp::analysis)

# How deep a walk may go is the stack's (PLATFORM_SUITES).
ulsp_add_test(analysis_types_limits_test
    SOURCES types/limits_test.cpp types/type_depth_test.cpp
    LINK    ulsp::analysis)

ulsp_add_test(analysis_types_golden_test
    LISTED_CASES
    SOURCES types/golden_test.cpp
    LINK    ulsp::analysis)
target_compile_definitions(analysis_types_golden_test PRIVATE
    ULSP_TYPES_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/types/fixtures")

# Receiver typing in resolution: golden edges for types/projects/, and the
# candidate -> certain gain over Tier 2 pinned (no certain edge lost).
ulsp_add_test(analysis_types_receiver_test
    LISTED_CASES
    SOURCES types/receiver_test.cpp types/gain_test.cpp types/case_labels_test.cpp
            types/static_receivers_test.cpp types/doubts_test.cpp
            types/open_members_test.cpp types/returned_values_test.cpp
            types/wrappers_test.cpp types/wrapper_tables_test.cpp
            types/macro_tokens_test.cpp
    LINK    ulsp::analysis)
target_compile_definitions(analysis_types_receiver_test PRIVATE
    ULSP_TYPES_PROJECTS="${CMAKE_CURRENT_SOURCE_DIR}/types/projects"
    ULSP_WRAPPER_TABLES="${CMAKE_CURRENT_SOURCE_DIR}/types/wrappers"
    ULSP_ANALYSIS_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")

# Tier 3's resolution gain on a checkout outside the repo (read-only). Not a
# ctest: build/release/tests/analysis/analysis_types_precision <root> <list>
add_executable(analysis_types_precision types/precision_main.cpp)
# precision.hpp reuses the suites' helpers, which include gtest.
target_link_libraries(analysis_types_precision PRIVATE ulsp::analysis GTest::gtest ulsp_warnings ulsp_sanitizers)

ulsp_add_test(analysis_incremental_test
    SOURCES incremental_test.cpp
    LINK    ulsp::analysis)

# Every fixture language: the raw incremental path against a fresh parse, by
# what is extracted; then the full-reparse net (cadence and save).
ulsp_add_test(analysis_incremental_facts_test
    LISTED_CASES
    SOURCES incremental_facts_test.cpp
    LINK    ulsp::analysis)

# Hostile input for every compiled-in language: malformed, not UTF-8, CRLF,
# astral-plane, truncated, mutated. No crash, well-formed facts.
ulsp_add_test(analysis_hostile_text_test
    LISTED_CASES
    SOURCES hostile_text_test.cpp facts_bounds_test.cpp
    LINK    ulsp::analysis)
# Deeply nested, and what a thread's time is: these ask the system it runs on
# (PLATFORM_SUITES, scripts/lib/suite-shards.ts).
ulsp_add_test(analysis_robustness_test
    LISTED_CASES
    SOURCES robustness_test.cpp scope_walks_test.cpp time_limit_test.cpp project_config_test.cpp
            compile_commands_test.cpp
            resolve_deep_bases_test.cpp text_regex_test.cpp nested_text_test.cpp
            error_recovery_test.cpp
    LINK    ulsp::analysis)
# Patterns that start at the root run apart from the rest: same matches;
# a leading run of siblings is read off the tree, not matched: same matches;
# and a node's parent comes off a cursor instead of a walk from the root: same parent.
ulsp_add_test(analysis_rooted_patterns_test
    SOURCES rooted_patterns_test.cpp leading_runs_test.cpp parent_cache_test.cpp
            type_parameter_lists_test.cpp
    LINK    ulsp::analysis)
# Work, not time: extraction grows with a run of comment lines, a scope's
# imports or a file's records, and the type walk with a node's children, not
# with their square. What analysis asks
# tree-sitter for is counted through the linker (GNU ld's --wrap, tree_reads.cpp),
# and what it allocates through the suite's own operator new (allocations.cpp).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    ulsp_add_test(analysis_work_test
        SOURCES sibling_runs_work_test.cpp scope_walks_work_test.cpp types/work_test.cpp
                doc_comments_work_test.cpp
                annotate_work_test.cpp tree_reads.cpp allocations.cpp
        LINK    ulsp::analysis)
    foreach(_read ts_node_child ts_node_named_child ts_node_field_name_for_child
            ts_node_field_name_for_named_child ts_node_start_byte ts_node_child_by_field_id
            ts_node_child_by_field_name ts_node_parent ts_node_next_sibling ts_node_prev_sibling
            ts_node_next_named_sibling ts_node_prev_named_sibling
            ts_node_descendant_for_byte_range ts_tree_cursor_goto_first_child ts_tree_cursor_goto_next_sibling)
        target_link_options(analysis_work_test PRIVATE -Wl,--wrap=${_read})
    endforeach()
    # A shared library's calls are bound where it is linked, out of --wrap's reach: every
    # count was 0. The suite links what the library is made of instead.
    if(BUILD_SHARED_LIBS)
        target_sources(analysis_work_test PRIVATE $<TARGET_OBJECTS:ulsp_analysis>)
        target_link_libraries(analysis_work_test
            PRIVATE $<TARGET_PROPERTY:ulsp_analysis,LINK_LIBRARIES>)
    endif()
endif()
foreach(_suite analysis_incremental_facts_test analysis_hostile_text_test
        analysis_robustness_test analysis_rooted_patterns_test)
    target_compile_definitions(${_suite} PRIVATE
        ULSP_ANALYSIS_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
endforeach()
target_compile_definitions(analysis_rooted_patterns_test PRIVATE
    ULSP_PLUGIN_SAMPLES="${CMAKE_CURRENT_SOURCE_DIR}/../plugins")

# Compiling queries on many workers at once: the tsan lane's subject.
ulsp_add_test(analysis_query_concurrency_test
    SOURCES query_concurrency_test.cpp
    LINK    ulsp::analysis
    LABELS  concurrency)

ulsp_add_test(analysis_cancellation_test
    SOURCES cancellation_test.cpp
    LINK    ulsp::analysis
    LABELS  concurrency)

# Work again, counted in basic blocks (tests/support/steps.hpp). What resolving a call costs is lost
# among the steps of parsing its file: a suite of its own, which does not count those.
if(ULSP_COUNT_STEPS)
    ulsp_add_test(analysis_steps_test
        SOURCES language_load_steps_test.cpp node_steps_test.cpp query_steps_test.cpp
                route_patterns_steps_test.cpp stop_steps_test.cpp text_steps_test.cpp
                types_steps_test.cpp xml_doc_steps_test.cpp
        LINK    ulsp::analysis)
    ulsp_count_steps(analysis_steps_test ulsp_analysis)
    ulsp_count_steps(analysis_steps_test vendor_tree_sitter)

    ulsp_add_test(analysis_resolve_steps_test
        SOURCES barrel_steps_test.cpp change_steps_test.cpp csharp_projects_steps_test.cpp
                kotlin_extensions_steps_test.cpp rust_modules_steps_test.cpp
                rust_links_steps_test.cpp python_steps_test.cpp
        LINK    ulsp::analysis)
    ulsp_count_steps(analysis_resolve_steps_test ulsp_analysis UNCOUNTED src/extract src/parse)

    ulsp_add_test(analysis_cpp_steps_test
        SOURCES cpp_steps_test.cpp resolve_cut_steps_test.cpp resolve_ways_steps_test.cpp
        LINK    ulsp::analysis)
    ulsp_count_steps(analysis_cpp_steps_test ulsp_analysis)
endif()

# Throughput of tags-only extraction, MB/s per core. Not a ctest: timing in a
# Debug or sanitizer build means nothing. Run from an optimised build:
#   build/<preset>/tests/analysis/analysis_extract_bench
add_executable(analysis_extract_bench extract_bench.cpp)
target_link_libraries(analysis_extract_bench PRIVATE ulsp::analysis ulsp_warnings ulsp_sanitizers)
target_compile_definitions(analysis_extract_bench PRIVATE
    ULSP_ANALYSIS_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")

# Search latency at 1M synthetic symbols (exact <= 0.5 ms, fuzzy p99 <= 5 ms).
# Not a ctest, for the same reason:
#   build/release/tests/analysis/analysis_search_bench [symbols]
add_executable(analysis_search_bench search_bench.cpp)
target_link_libraries(analysis_search_bench PRIVATE ulsp::analysis ulsp_warnings ulsp_sanitizers)

# libFuzzer targets: bytes x language id -> extract (fuzz_extract); random
# constraint sets and sources of every language with type rules -> Tier 3
# (fuzz_types). No crash, bounded time.
# Clang only; configure with -DULSP_BUILD_FUZZ=ON (and ULSP_SANITIZE=address,undefined).
if(ULSP_BUILD_FUZZ)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "ULSP_BUILD_FUZZ needs clang (libFuzzer); CMAKE_CXX_COMPILER is "
            "${CMAKE_CXX_COMPILER_ID}. Configure with -DCMAKE_CXX_COMPILER=clang++.")
    endif()
    add_executable(fuzz_extract fuzz_extract.cpp)
    add_executable(fuzz_types types/fuzz_types.cpp)
    target_compile_definitions(fuzz_types PRIVATE
        ULSP_TYPES_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/types/fixtures")
    foreach(_fuzz fuzz_extract fuzz_types)
        target_link_libraries(${_fuzz} PRIVATE ulsp::analysis ulsp_warnings ulsp_sanitizers)
        target_compile_options(${_fuzz} PRIVATE -fsanitize=fuzzer)
        target_link_options(${_fuzz} PRIVATE -fsanitize=fuzzer)
    endforeach()
endif()
