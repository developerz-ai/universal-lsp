# analysis — the translation layer. Turns tree-sitter output and plugin Tier 2/3
# rules into calls against graph-lite's generic node/edge API: "symbol" becomes a
# node type, "calls" becomes an edge type.
#
# This is the ONLY place where LSP vocabulary and graph vocabulary are allowed to
# meet. Every concept name that graph-lite is forbidden to know lives here.
#
# Links the tree-sitter runtime and every fetched grammar (cmake/Grammars.cmake).
# graph-lite never links this — the dependency runs one way.
add_library(ulsp_analysis
    src/extract/binding_regions.cpp
    src/extract/bindings.cpp
    src/extract/code_spans.cpp
    src/extract/code_words.cpp
    src/extract/prose.cpp
    src/extract/python_names.cpp
    src/extract/python_arms.cpp
    src/extract/called_on.cpp
    src/extract/past_class.cpp
    src/extract/python_cls.cpp
    src/extract/python_quoted.cpp
    src/extract/python_values.cpp
    src/extract/collector.cpp
    src/extract/collector_finish.cpp
    src/extract/checked_classes.cpp
    src/extract/collector_defs.cpp
    src/extract/csharp_type_identity.cpp
    src/extract/collector_imports.cpp
    src/extract/collector_attributes.cpp
    src/extract/collector_locals.cpp
    src/extract/collector_refs.cpp
    src/extract/collector_runs.cpp
    src/extract/bound_imports.cpp
    src/extract/cpp_access.cpp
    src/extract/cpp_arguments.cpp
    src/extract/cpp_arity.cpp
    src/extract/cpp_spelling.cpp
    src/extract/cpp_given.cpp
    src/extract/cpp_locals.cpp
    src/extract/cpp_macro_bodies.cpp
    src/extract/cpp_macro_use.cpp
    src/extract/cpp_type_defaults.cpp
    src/extract/cpp_preprocessor.cpp
    src/extract/cpp_regions.cpp
    src/extract/cpp_receivers.cpp
    src/extract/cpp_scopes.cpp
    src/extract/cpp_types.cpp
    src/extract/cpp_uses.cpp
    src/extract/rails_routes.cpp
    src/extract/roles.cpp
    src/extract/route_names.cpp
    src/extract/route_prefixes.cpp
    src/extract/route_routers.cpp
    src/extract/routes.cpp
    src/extract/collector_routes.cpp
    src/extract/collector_tests.cpp
    src/extract/argument_counts.cpp
    src/extract/type_counts.cpp
    src/extract/swift_labels.cpp
    src/extract/associations.cpp
    src/extract/function_arity.cpp
    src/extract/global_paths.cpp
    src/extract/block_scopes.cpp
    src/extract/collector_snippets.cpp
    src/extract/lua_handed.cpp
    src/extract/ruby_delegates.cpp
    src/extract/ruby_examples.cpp
    src/extract/ruby_factories.cpp
    src/extract/ruby_rebinds.cpp
    src/extract/ruby_visibility.cpp
    src/extract/constructors.cpp
    src/extract/csharp_records.cpp
    src/extract/capital.cpp
    src/extract/def_attributes.cpp
    src/extract/own_block_heads.cpp
    src/extract/def_cut.cpp
    src/extract/def_extents.cpp
    src/extract/doc_comments.cpp
    src/extract/doc_text.cpp
    src/extract/facts_cache.cpp
    src/extract/facts_dump.cpp
    src/extract/facts_places.cpp
    src/extract/file_facts.cpp
    src/extract/framework_runs.cpp
    src/extract/import_scopes.cpp
    src/extract/script_blocks.cpp
    src/extract/java_switch.cpp
    src/extract/jvm_receiver.cpp
    src/extract/nested_spans.cpp
    src/extract/operator_names.cpp
    src/extract/lexical_hints.cpp
    src/extract/line_comments.cpp
    src/extract/type_parameters.cpp
    src/extract/rules_from_plugin.cpp
    src/extract/rust_attributes.cpp
    src/extract/scala_imports.cpp
    src/extract/rust_given_items.cpp
    src/extract/rust_macro_items.cpp
    src/extract/rust_macro_names.cpp
    src/extract/rust_path_refs.cpp
    src/extract/rust_tokens.cpp
    src/extract/script_files.cpp
    src/extract/signatures.cpp
    src/extract/skip_policy.cpp
    src/extract/symbol_key.cpp
    src/extract/type_parameters.cpp
    src/extract/typescript_accepts.cpp
    src/extract/typescript_signatures.cpp
    src/extract/parameter_list.cpp
    src/extract/vocabulary.cpp
    src/extract/xml_doc.cpp
    src/grammars/official_languages.cpp
    src/grammars/registry.cpp
    src/graph/code_graph.cpp
    src/graph/graph_sink.cpp
    src/graph/materializer.cpp
    src/graph/owner_kinds.cpp
    src/graph/vocabulary.cpp
    src/index/beside_code.cpp
    src/index/interval_index.cpp
    src/index/doc_heads.cpp
    src/index/symbol_table.cpp
    src/parse/c_auto.cpp
    src/parse/enum_macros.cpp
    src/parse/go_new.cpp
    src/parse/extraction_query.cpp
    src/parse/extraction_text.cpp
    src/parse/extractor_version.cpp
    src/parse/format_names.cpp
    src/parse/injections.cpp
    src/parse/interactive_tree.cpp
    src/parse/language_registry.cpp
    src/parse/plugin_languages.cpp
    src/parse/leading_runs.cpp
    src/parse/quoted_types.cpp
    src/parse/local_captures.cpp
    src/parse/local_names.cpp
    src/parse/pattern_fields.cpp
    src/parse/locals.cpp
    src/parse/lua_pattern.cpp
    src/parse/node_parts.cpp
    src/parse/parent_cache.cpp
    src/parse/siblings.cpp
    src/parse/parser_pool.cpp
    src/parse/prefix_macros.cpp
    src/parse/query_predicates.cpp
    src/parse/query_runner.cpp
    src/parse/rooted_patterns.cpp
    src/parse/route_patterns.cpp
    src/parse/text_regex.cpp
    src/parse/time_limit.cpp
    src/parse/ts_tokens.cpp
    src/parse/ts_unread.cpp
    src/parse/unseen_macros.cpp
    src/rank/pagerank_job.cpp
    src/rank/score.cpp
    src/resolve/closed_sets.cpp
    src/resolve/attribute_names.cpp
    src/resolve/autoload.cpp
    src/resolve/companions.cpp
    src/resolve/constructors.cpp
    src/resolve/counted_calls.cpp
    src/resolve/cpp_declarations.cpp
    src/resolve/cpp_directives.cpp
    src/resolve/cpp_answers.cpp
    src/resolve/cpp_bare.cpp
    src/resolve/cpp_blocks.cpp
    src/resolve/cpp_given.cpp
    src/resolve/cpp_branches.cpp
    src/resolve/cpp_entities.cpp
    src/resolve/cpp_fixtures.cpp
    src/resolve/cpp_lookup.cpp
    src/resolve/cpp_macros.cpp
    src/resolve/c_scopes.cpp
    src/resolve/cpp_names.cpp
    src/resolve/cpp_opened.cpp
    src/resolve/cpp_aliases.cpp
    src/resolve/cpp_associated.cpp
    src/resolve/cpp_overloads.cpp
    src/resolve/cpp_bases.cpp
    src/resolve/cpp_receivers.cpp
    src/resolve/cpp_standard.cpp
    src/resolve/facts_source.cpp
    src/resolve/definition_readers.cpp
    src/resolve/file_set.cpp
    src/resolve/function_types.cpp
    src/resolve/elixir_callbacks.cpp
    src/resolve/go_interfaces.cpp
    src/resolve/go_modules.cpp
    src/resolve/imported_names.cpp
    src/resolve/imported_values.cpp
    src/resolve/accessors.cpp
    src/resolve/ambient_modules.cpp
    src/resolve/shared_packages.cpp
    src/resolve/signatures.cpp
    src/resolve/import_files.cpp
    src/resolve/imports.cpp
    src/resolve/global_types.cpp
    src/resolve/in_place.cpp
    src/resolve/imports_csharp.cpp
    src/resolve/imports_jvm_php.cpp
    src/resolve/variable_receivers.cpp
    src/resolve/wrappers.cpp
    src/resolve/imports_elixir.cpp
    src/resolve/import_stems.cpp
    src/resolve/imports_native.cpp
    src/resolve/imports_python.cpp
    src/resolve/imports_sass.cpp
    src/resolve/imports_swift.cpp
    src/resolve/included_text.cpp
    src/resolve/inherited_types.cpp
    src/resolve/import_namespaces.cpp
    src/resolve/import_readers.cpp
    src/resolve/invalidation.cpp
    src/resolve/path_readers.cpp
    src/resolve/keyword_args.cpp
    src/resolve/java_parameters.cpp
    src/resolve/jvm_source_roots.cpp
    src/resolve/kept_inside.cpp
    src/resolve/kotlin_extensions.cpp
    src/resolve/kotlin_lookup.cpp
    src/resolve/kotlin_members.cpp
    src/resolve/extension_names.cpp
    src/resolve/extensions.cpp
    src/resolve/lookup.cpp
    src/resolve/lookup_global.cpp
    src/resolve/lookup_nested.cpp
    src/resolve/base_order.cpp
    src/resolve/lua_modules.cpp
    src/resolve/csharp_type_lookup.cpp
    src/resolve/outcome.cpp
    src/resolve/overloads.cpp
    src/resolve/overloads_beside.cpp
    src/resolve/swift_labels.cpp
    src/resolve/package_paths.cpp
    src/resolve/package_targets.cpp
    src/resolve/paths.cpp
    src/resolve/cargo_crates.cpp
    src/resolve/cargo_manifest.cpp
    src/resolve/csharp_kin.cpp
    src/resolve/csharp_projects.cpp
    src/resolve/msbuild.cpp
    src/resolve/msbuild_items.cpp
    src/resolve/toml.cpp
    src/resolve/written_types.cpp
    src/resolve/xml.cpp
    src/resolve/project_config.cpp
    src/resolve/compile_commands.cpp
    src/resolve/qualified_names.cpp
    src/resolve/receivers.cpp
    src/resolve/qualified_receivers.cpp
    src/resolve/member_paths.cpp
    src/resolve/member_writes.cpp
    src/resolve/written_elsewhere.cpp
    src/resolve/module_names.cpp
    src/resolve/override_rules.cpp
    src/resolve/overrides.cpp
    src/resolve/overrides_mixed.cpp
    src/resolve/overrides_across.cpp
    src/resolve/overrides_expected.cpp
    src/resolve/proven_bases.cpp
    src/resolve/proven_refs.cpp
    src/resolve/providers.cpp
    src/resolve/python_bound.cpp
    src/resolve/python_exports.cpp
    src/resolve/python_name.cpp
    src/resolve/python_reach.cpp
    src/resolve/python_readers.cpp
    src/resolve/python_receivers.cpp
    src/resolve/python_scopes.cpp
    src/resolve/python_super.cpp
    src/resolve/python_types.cpp
    src/resolve/python_uses.cpp
    src/resolve/quoted_programs.cpp
    src/resolve/receiver_members.cpp
    src/resolve/members_apart.cpp
    src/resolve/records.cpp
    src/resolve/record_entries.cpp
    src/resolve/record_imports.cpp
    src/resolve/reexports.cpp
    src/resolve/packed_edges.cpp
    src/resolve/resolve_file.cpp
    src/resolve/resolver.cpp
    src/resolve/resolver_configs.cpp
    src/resolve/reverse_names.cpp
    src/resolve/ruby_actions.cpp
    src/resolve/ruby_ancestors.cpp
    src/resolve/ruby_associations.cpp
    src/resolve/ruby_autoload.cpp
    src/resolve/ruby_built_on.cpp
    src/resolve/ruby_constants.cpp
    src/resolve/routes.cpp
    src/resolve/ruby_blocks.cpp
    src/resolve/ruby_methods.cpp
    src/resolve/rust_given.cpp
    src/resolve/rust_kinds.cpp
    src/resolve/rust_names.cpp
    src/resolve/rust_macro_blocks.cpp
    src/resolve/rust_macros.cpp
    src/resolve/rust_layout.cpp
    src/resolve/rust_modules.cpp
    src/resolve/rust_moved.cpp
    src/resolve/rust_items.cpp
    src/resolve/rust_paths.cpp
    src/resolve/rust_places.cpp
    src/resolve/php_magic.cpp
    src/resolve/rust_blocks.cpp
    src/resolve/rust_shown.cpp
    src/resolve/rust_crates.cpp
    src/resolve/rust_taken.cpp
    src/resolve/rust_tree.cpp
    src/resolve/rust_tree_mounts.cpp
    src/resolve/rust_uses.cpp
    src/resolve/saved_files.cpp
    src/resolve/shifted_facts.cpp
    src/resolve/synthesize.cpp
    src/resolve/table_reads.cpp
    src/resolve/translation_unit.cpp
    src/resolve/tsconfig_files.cpp
    src/resolve/typed_receivers.cpp
    src/resolve/type_guards.cpp
    src/resolve/type_names.cpp
    src/resolve/unseen_names.cpp
    src/resolve/whole_names.cpp
    src/search/bm25.cpp
    src/search/fuzzy.cpp
    src/search/prefix.cpp
    src/search/hit_lists.cpp src/search/query_meaning.cpp src/search/routes.cpp
    src/search/query_parse.cpp
    src/search/question.cpp
    src/search/symbol_search.cpp
    src/search/trigram.cpp
    src/support/strings.cpp
    src/types/aliases.cpp
    src/types/annotate.cpp
    src/types/annotations.cpp
    src/types/arguments.cpp
    src/types/bindings.cpp
    src/types/called_types.cpp
    src/types/calls.cpp
    src/types/conditions.cpp
    src/types/conflicts.cpp
    src/types/constructions.cpp
    src/types/declarations.cpp
    src/types/decorators.cpp
    src/types/declarators.cpp
    src/types/destructuring.cpp
    src/types/diagnostics.cpp
    src/types/doc_types.cpp
    src/types/doubts.cpp
    src/types/expected.cpp
    src/types/expressions.cpp
    src/types/extensions.cpp
    src/types/generalize.cpp
    src/types/generator.cpp
    src/types/hidden_functions.cpp
    src/types/hints.cpp
    src/types/hoist.cpp
    src/types/infer.cpp
    src/types/intersections.cpp
    src/types/literals.cpp
    src/types/macro_tokens.cpp
    src/types/members.cpp
    src/types/members_gen.cpp
    src/types/narrowing.cpp
    src/types/parameters.cpp
    src/types/provided.cpp
    src/types/parts.cpp
    src/types/places.cpp
    src/types/patterns.cpp
    src/types/rebinds.cpp
    src/types/receiver_methods.cpp
    src/types/render.cpp
    src/types/rests.cpp
    src/types/rule_index.cpp
    src/types/rules.cpp
    src/types/self_calls.cpp
    src/types/solver.cpp
    src/types/switches.cpp
    src/types/term.cpp
    src/types/unnamed_types.cpp
    src/types/value_writes.cpp
    src/types/values.cpp
    src/types/wakeup.cpp)
add_library(ulsp::analysis ALIAS ulsp_analysis)

target_include_directories(ulsp_analysis PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)

target_link_libraries(ulsp_analysis
    PUBLIC  graph-lite::graph-lite ulsp::engine vendor::tree_sitter vendor::unordered_dense
    PRIVATE ulsp_warnings ulsp_sanitizers vendor::yyjson)

# Three quarters of the files here include the facts of a file.
ulsp_precompile(ulsp_analysis
    algorithm filesystem functional map string string_view unordered_map vector
    analysis/extract/file_facts.hpp)

if(ULSP_BUILD_FUZZ)
    # libFuzzer steers by the code an input reaches: without this it sees the target's
    # own file only, and mutates at random (tests/analysis/CMakeLists.txt).
    target_compile_options(ulsp_analysis PRIVATE -fsanitize=fuzzer-no-link)
endif()

ulsp_add_grammar_registry(ulsp_analysis)

# What a process must know of every language without running its plugin's Lua
# (analysis/official_languages.hpp). A program of our own loads the plugins once, here:
# one that does not load fails this build, and the table cannot fall behind plugins/.
# It links the plugin loader alone, so a lint job that needs only this header builds no
# grammar and no engine.
add_executable(ulsp_language_table
    src/extract/rules_from_plugin.cpp
    src/grammars/language_table_main.cpp
    src/types/rules.cpp)
target_include_directories(ulsp_language_table PRIVATE include)
target_link_libraries(ulsp_language_table
    PRIVATE ulsp::plugin vendor::tree_sitter ulsp_warnings ulsp_sanitizers)
set(_generated "${CMAKE_CURRENT_BINARY_DIR}/generated")
add_custom_command(
    OUTPUT "${_generated}/language_table.inc"
    # Named relative to where it runs: on Windows `main` gets its arguments in the
    # active code page, which may not spell the build directory.
    COMMAND ulsp_language_table grammars.spec language_table.inc
    WORKING_DIRECTORY "${_generated}"
    # The plugins are text inside ulsp_plugin. Where the libraries are shared, the program
    # is not linked again when one changes: each has to be named here.
    DEPENDS ulsp_language_table ulsp_plugin vendor_tree_sitter "${_generated}/grammars.spec"
    COMMENT "Reading the official plugins into language_table.inc"
    VERBATIM)
target_sources(ulsp_analysis PRIVATE "${_generated}/language_table.inc")
add_custom_target(ulsp_language_table_generated DEPENDS "${_generated}/language_table.inc")
add_dependencies(ulsp_generated ulsp_language_table_generated)

# What compiling each official query costs is found out here, once, and not by every process
# (analysis/parse/analyzed_queries.hpp). A source of its own, which no other one includes: a
# lint job that needs the generated headers builds no grammar for it.
add_executable(ulsp_analyze_queries
    "${PROJECT_SOURCE_DIR}/engine/src/core/hash.cpp"
    src/grammars/analyze_queries_main.cpp
    src/grammars/registry.cpp
    src/parse/c_auto.cpp
    src/parse/enum_macros.cpp
    src/parse/go_new.cpp
    src/parse/extraction_text.cpp
    src/parse/leading_runs.cpp
    src/parse/parent_cache.cpp
    src/parse/parser_pool.cpp
    src/parse/prefix_macros.cpp
    src/parse/rooted_patterns.cpp
    src/parse/route_patterns.cpp
    src/parse/siblings.cpp
    src/parse/time_limit.cpp
    src/parse/ts_tokens.cpp
    src/parse/ts_unread.cpp
    src/parse/unseen_macros.cpp
    "${_generated}/grammar_table.inc"
    "${_generated}/language_table.inc")
target_include_directories(ulsp_analyze_queries PRIVATE include src/parse "${_generated}")
target_link_libraries(ulsp_analyze_queries
    PRIVATE ulsp::plugin vendor::tree_sitter vendor::unordered_dense vendor::xxhash
            Threads::Threads ulsp_grammars ulsp_warnings ulsp_sanitizers)
add_custom_command(
    OUTPUT "${_generated}/analyzed_queries.cpp"
    COMMAND ulsp_analyze_queries analyzed_queries.cpp
    WORKING_DIRECTORY "${_generated}"
    DEPENDS ulsp_analyze_queries ulsp_plugin vendor_tree_sitter vendor_unordered_dense
            vendor_xxhash ulsp_grammars
    COMMENT "Analyzing the official plugins' queries into analyzed_queries.cpp"
    VERBATIM)
target_sources(ulsp_analysis PRIVATE "${_generated}/analyzed_queries.cpp")
