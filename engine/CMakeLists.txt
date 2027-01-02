# engine — the LSP daemon core: transport, sessions, workspaces, worker pools,
# scheduler, file-watch/debounce pipeline, Lua embedding, MCP front-end.
#
# Depends on graph-lite. graph-lite never depends back.
#
# ulsp_plugin — loading a plugin: the sandboxed Lua state, the schema, the official
# plugins' files. Apart from ulsp_engine because the build itself runs it
# (analysis/CMakeLists.txt, ulsp_language_table); it depends on nothing above core/.
add_library(ulsp_plugin
    src/core/allowlist.cpp
    src/core/beneath.cpp
    src/core/error.cpp
    src/core/handles.cpp
    src/core/mapped_file.cpp
    src/core/thread_time.cpp
    src/plugin/budget.cpp
    src/plugin/compile_rules.cpp
    src/plugin/compile_type_rules.cpp
    src/plugin/content_markers.cpp
    src/plugin/lua_state.cpp
    src/plugin/manifest.cpp
    src/plugin/official.cpp
    src/plugin/sandbox.cpp
    src/plugin/schema.cpp
    src/plugin/schema_rows.cpp
    src/plugin/table_readers.cpp)
add_library(ulsp::plugin ALIAS ulsp_plugin)
target_include_directories(ulsp_plugin
    PUBLIC  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(ulsp_plugin
    PUBLIC  vendor::yyjson # core/handles.hpp owns its documents
    PRIVATE ulsp_warnings ulsp_sanitizers vendor::lua)

add_library(ulsp_engine
    src/cli/answer.cpp
    src/cli/command.cpp
    src/cli/commands_checks.cpp
    src/cli/commands_index.cpp
    src/cli/commands_questions.cpp
    src/cli/commands_setup.cpp
    src/cli/completions.cpp
    src/cli/help.cpp
    src/core/arena.cpp
    src/core/cancel.cpp
    src/core/cgroup.cpp
    src/core/environment.cpp
    src/core/fair_queue.cpp
    src/core/file_identity.cpp
    src/core/file_lock.cpp
    src/core/hash.cpp
    src/core/heap.cpp
    src/core/helpers.cpp
    src/core/interactive_pool.cpp
    src/core/log.cpp
    src/core/private_dir.cpp
    src/core/private_publish.cpp
    src/core/shell_word.cpp
    src/core/metrics.cpp
    src/core/nearest.cpp
    src/core/owned_dir_posix.cpp
    src/core/owned_dir_win.cpp
    src/core/move_file.cpp
    src/core/owned_file.cpp
    src/core/stdio.cpp
    src/core/strand.cpp
    src/core/string_store.cpp
    src/core/thread_pool.cpp
    src/core/units.cpp
    src/crash/build.cpp
    src/crash/fields.cpp
    src/crash/files.cpp
    src/crash/record.cpp
    src/crash/terminate.cpp
    src/lsp/document_store.cpp
    src/lsp/server.cpp
    src/lsp/uri.cpp
    src/mcp/server.cpp
    src/mcp/tool_args.cpp
    src/plugin/lockfile.cpp
    src/plugin/registry.cpp
    src/plugin/sha256.cpp
    src/plugin/store.cpp
    src/plugin/tree.cpp
    src/rpc/dispatcher.cpp
    src/rpc/envelope.cpp
    src/rpc/json.cpp
    src/rpc/message.cpp
    src/rpc/message_order.cpp
    src/rpc/request_context.cpp
    src/rpc/session.cpp
    src/runner/parent_watch.cpp
    src/runner/runner.cpp
    src/text/line_index.cpp
    src/text/position.cpp
    src/transport/framing.cpp
    src/transport/stream_connection.cpp
    src/version.cpp
    src/watch/debounce.cpp
    src/workspace/config.cpp
    src/workspace/defaults.cpp
    src/workspace/file_table.cpp
    src/workspace/find_directories.cpp
    src/workspace/followed_config.cpp
    src/workspace/git_index.cpp
    src/workspace/gitignore.cpp
    src/workspace/left_out.cpp
    src/workspace/look_again.cpp
    src/workspace/settle.cpp
    src/workspace/toml_lite.cpp
    src/workspace/verdict.cpp
    src/workspace/stored_names.cpp
    src/workspace/walker.cpp
    src/workspace/why_left_out.cpp
    src/workspace/workspace.cpp
    src/workspace/workspace_rules.cpp
    src/workspace/worktree.cpp)
add_library(ulsp::engine ALIAS ulsp_engine)

# One watcher backend and one directory lister per platform (engine/include/engine/watch/watcher.hpp).
if(WIN32)
    target_sources(ulsp_engine PRIVATE src/crash/handler_win.cpp src/runner/windows_stdio.cpp
        src/watch/rdcw.cpp
        src/workspace/dir_reader_win.cpp)
    target_link_libraries(ulsp_engine PRIVATE advapi32 bcrypt ntdll)
elseif(APPLE)
    target_sources(ulsp_engine PRIVATE src/crash/handler_posix.cpp src/crash/unwind_mac.cpp
        src/watch/fsevents.cpp src/watch/marker_dir.cpp src/workspace/dir_reader_posix.cpp)
    target_link_libraries(ulsp_engine PRIVATE "-framework CoreServices")
    # core/heap.cpp references mimalloc's mi_collect weakly: null in a binary
    # that links no mimalloc (tests, sanitizer builds). ELF leaves an undefined
    # weak reference null by itself; Apple's linker must be told the symbol may
    # stay undefined, or the link fails: that of the library, where it is shared, and of
    # each binary, where it is not.
    target_link_options(ulsp_engine PUBLIC "LINKER:-U,_mi_collect")
else()
    target_sources(ulsp_engine PRIVATE src/crash/handler_posix.cpp src/crash/unwind_linux.cpp
        src/watch/inotify.cpp src/workspace/dir_reader_posix.cpp)
    # Only FSEvents needs it; built and tested here too, where most changes are made.
    target_sources(ulsp_engine PRIVATE src/watch/marker_dir.cpp)
endif()

# What a crash file says it came from (docs/engine/crash-reports.md). The release
# recipes pass the commit; a development tree has none, because the one it was
# configured at is wrong after the next commit.
set(ULSP_COMMIT "unknown" CACHE STRING "The commit this build is of, for release builds")
set_source_files_properties(src/crash/build.cpp PROPERTIES
    COMPILE_DEFINITIONS "ULSP_COMMIT=\"${ULSP_COMMIT}\"")
# A sanitizer's handlers say more than ours: the crash handlers stay out of its way.
if(NOT ULSP_SANITIZE STREQUAL "OFF")
    set_source_files_properties(src/crash/handler_posix.cpp src/crash/handler_win.cpp PROPERTIES
        COMPILE_DEFINITIONS ULSP_SANITIZED)
endif()

target_include_directories(ulsp_engine
    PUBLIC  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

find_package(Threads REQUIRED)

# yyjson is PUBLIC: rpc/json.hpp hands its value types to handlers. Asio stays
# PRIVATE: no public header names an Asio type.
target_link_libraries(ulsp_engine
    PUBLIC  ulsp::plugin graph-lite::graph-lite Threads::Threads vendor::yyjson vendor::unordered_dense
    PRIVATE ulsp_warnings ulsp_sanitizers vendor::xxhash vendor::lua vendor::asio)

# Official plugins (plugins/<dir>/) compiled in: the binary reads no plugin file at
# runtime and has no install step. official.cpp includes the generated table.
#
# Generated at configure time, not build time, so a configure-only consumer
# (CI's clang-tidy job) sees the include. Every plugin file is a configure
# dependency: editing one re-runs this, and the table is rewritten only when its
# content changed.
file(GLOB_RECURSE _official_plugin_files CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/plugins/*")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    ${_official_plugin_files} "${PROJECT_SOURCE_DIR}/cmake/EmbedPlugins.cmake")
set(_plugin_gen "${CMAKE_CURRENT_BINARY_DIR}/generated")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -DPLUGINS_DIR=${PROJECT_SOURCE_DIR}/plugins
            -DOUT=${_plugin_gen}/official_plugins.inc
            -P "${PROJECT_SOURCE_DIR}/cmake/EmbedPlugins.cmake"
    COMMAND_ERROR_IS_FATAL ANY)
target_include_directories(ulsp_plugin PRIVATE "${_plugin_gen}")

# The C++ files this build is made of, by repository path: the only source places
# a log line or a crash file may name (core/allowlist.cpp). tests/ is not shipped.
# Configure-time like the table above; rewritten only when the list changed.
file(GLOB_RECURSE _ulsp_sources CONFIGURE_DEPENDS RELATIVE "${PROJECT_SOURCE_DIR}"
    "${PROJECT_SOURCE_DIR}/engine/*.cpp" "${PROJECT_SOURCE_DIR}/engine/*.hpp"
    "${PROJECT_SOURCE_DIR}/engine/*.h" "${PROJECT_SOURCE_DIR}/analysis/*.cpp"
    "${PROJECT_SOURCE_DIR}/analysis/*.hpp" "${PROJECT_SOURCE_DIR}/analysis/*.h"
    "${PROJECT_SOURCE_DIR}/daemon/*.cpp" "${PROJECT_SOURCE_DIR}/cli/*.cpp")
list(SORT _ulsp_sources)
set(_sources_inc "// Generated by engine/CMakeLists.txt. Do not edit.\n")
foreach(_source IN LISTS _ulsp_sources)
    string(APPEND _sources_inc "\"${_source}\",\n")
endforeach()
file(WRITE "${_plugin_gen}/source_files.inc.new" "${_sources_inc}")
configure_file("${_plugin_gen}/source_files.inc.new" "${_plugin_gen}/source_files.inc" COPYONLY)

# `ulsp update` (ADR 0016): the only code in the product that touches the
# network. Its own library, linked into the `ulsp` executable's command dispatch
# and never into ulsp_engine — every serving path runs from ulsp_engine, so a
# serving process cannot reach TLS even by accident. scripts/lint/no-network.ts
# keeps socket and TLS calls inside src/update/.
add_library(ulsp_update
    src/update/archive.cpp
    src/update/auto_policy.cpp
    src/update/auto_update.cpp
    src/update/command.cpp
    src/update/http.cpp
    src/update/http_wire.cpp
    src/update/install_location.cpp
    src/update/notice.cpp
    src/update/release.cpp
    src/update/replace.cpp
    src/update/self_update.cpp
    src/update/socket.cpp
    src/update/start_check.cpp
    src/update/state.cpp
    src/update/stream.cpp
    src/update/trust_store.cpp
    src/update/verify.cpp)
add_library(ulsp::update ALIAS ulsp_update)
target_include_directories(ulsp_update
    PUBLIC  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(ulsp_update
    PUBLIC  ulsp::engine
    PRIVATE ulsp_warnings ulsp_sanitizers vendor::mbedtls vendor::monocypher vendor::tinf)
if(WIN32)
    # The ROOT certificate store; Winsock.
    target_link_libraries(ulsp_update PRIVATE crypt32 ws2_32)
endif()

# The release signing public key, compiled in. The release workflow signs
# SHA256SUMS with its secret half (ULSP_MINISIGN_KEY) and verifies with this file.
set(_release_key "${PROJECT_SOURCE_DIR}/packaging/minisign.pub")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_release_key}")
file(READ "${_release_key}" _release_key_text)
file(CONFIGURE OUTPUT "${_plugin_gen}/release_key.inc"
    CONTENT "R\"ulsp(${_release_key_text})ulsp\"\n" @ONLY)
target_include_directories(ulsp_update PRIVATE "${_plugin_gen}")

# `ulsp install --client` / `uninstall`: MCP client configuration. No network.
# `ulsp plugin install|update` (ADR 0018): fetches plugin archives through
# ulsp_update's HTTP client, the one place that may; never part of ulsp_engine.
add_library(ulsp_install
    src/install/clients.cpp
    src/install/command.cpp
    src/install/config_publication.cpp
    src/install/config_recovery.cpp
    src/install/config_staging.cpp
    src/install/diff.cpp
    src/install/entry_update.cpp
    src/install/install_steps.cpp
    src/install/installer.cpp
    src/install/json_edit.cpp
    src/install/json_scan.cpp
    src/install/plugin_command.cpp
    src/install/plugin_install.cpp
    src/install/plugin_source.cpp
    src/install/plugin_stage.cpp
    src/install/plugin_tree.cpp
    src/install/project_entry.cpp
    src/install/text_block.cpp
    src/install/toml_scan.cpp
    src/install/uninstall.cpp)
add_library(ulsp::install ALIAS ulsp_install)
target_include_directories(ulsp_install
    PUBLIC  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(ulsp_install
    PUBLIC  ulsp::engine
    PRIVATE ulsp_warnings ulsp_sanitizers ulsp::update ulsp::index)

# ulsp_index — the integration core over engine + analysis: the per-workspace
# indexer (index/), its persistent cache (cache/), the answer renderers MCP
# and the CLI share (render/), the batch CLI verbs (cli/), the LSP backend
# (lsp/ past lifecycle and text sync), the MCP code tools (mcp/ beyond server
# + status), the write tools' edit layer (edit/), and the workspace registry
# and hosts those answer from (session/, ADR 0015). A library of its
# own because analysis already depends on ulsp_engine: this is where the two
# meet, and the `ulsp` binary links it.
add_library(ulsp_index
    src/cache/checkpoint.cpp
    src/cache/checkpoint_dir.cpp
    src/cache/cold_block.cpp
    src/cache/cpp_facts_codec.cpp
    src/cache/facts_codec.cpp
    src/cache/facts_parts.cpp
    src/cache/facts_store.cpp
    src/cache/location.cpp
    src/cache/marker.cpp
    src/cache/merkle.cpp
    src/cache/overlay.cpp
    src/cache/pack_store.cpp
    src/cache/proven_refs_codec.cpp
    src/cache/resolve_codec.cpp
    src/cache/stored_resolutions.cpp
    src/cache/snapshot_export.cpp
    src/cache/sweep.cpp
    src/cache/ulix.cpp
    src/cache/usage.cpp
    src/cache/view_codec.cpp
    src/cache/workspace_root.cpp
    src/cli/cli.cpp
    src/cli/command_line.cpp
    src/cli/doctor_entries.cpp
    src/cli/hook_hint.cpp
    src/cli/session.cpp
    src/cli/changed_input.cpp
    src/cli/verbs_affected.cpp
    src/cli/verbs_bench.cpp
    src/cli/verbs_cache.cpp
    src/cli/verbs_doctor.cpp
    src/cli/verbs_export.cpp
    src/cli/verbs_hook.cpp
    src/cli/verbs_index.cpp
    src/cli/verbs_mcp.cpp
    src/cli/verbs_path.cpp
    src/cli/verbs_query.cpp
    src/cli/verbs_report.cpp
    src/cli/verbs_sg.cpp
    src/edit/closed_places.cpp
    src/edit/definition_guard.cpp
    src/edit/include_guards.cpp
    src/edit/made_paths.cpp
    src/edit/move_doubts.cpp
    src/edit/move_entries.cpp
    src/edit/move_files.cpp
    src/edit/move_leads.cpp
    src/edit/move_mentions.cpp
    src/edit/move_own_paths.cpp
    src/edit/move_paths.cpp
    src/edit/move_plan.cpp
    src/edit/move_python.cpp
    src/edit/move_refusals.cpp
    src/edit/move_respell.cpp
    src/edit/move_script.cpp
    src/edit/move_subjects.cpp
    src/edit/python_items.cpp
    src/edit/python_names.cpp
    src/edit/python_package.cpp
    src/edit/python_roots.cpp
    src/edit/python_uses.cpp
    src/edit/reindent.cpp
    src/edit/staging_record.cpp
    src/edit/stagings.cpp
    src/edit/stopped_moves.cpp
    src/edit/structural_rewrite.cpp
    src/export/sqlite_export.cpp
    src/edit/text_edit.cpp
    src/edit/unread_imports.cpp
    src/edit/workspace_links.cpp
    src/index/affected.cpp
    src/index/affected_walk.cpp
    src/index/outside_tests.cpp
    src/index/given_tests.cpp
    src/index/implied_uses.cpp
    src/index/made_by_name.cpp
    src/index/named_programs.cpp
    src/index/aliases.cpp
    src/index/architecture.cpp
    src/index/association_users.cpp
    src/index/asked_name.cpp
    src/index/asked_words.cpp
    src/index/candidate_sets.cpp
    src/index/changed_seeds.cpp
    src/index/container_uses.cpp
    src/index/def_shape.cpp
    src/index/diff_lines.cpp
    src/index/disk_looks.cpp
    src/index/doc_mentions.cpp
    src/index/asked_files.cpp
    src/index/explore_rank.cpp
    src/index/explore_terms.cpp
    src/index/explore_walk.cpp
    src/index/asked_text.cpp
    src/index/file_answers.cpp
    src/index/twin_files.cpp
    src/index/unified_diff.cpp
    src/index/unread_files.cpp
    src/index/export.cpp
    src/index/extract_job.cpp
    src/index/file_record.cpp
    src/index/file_judge.cpp
    src/index/file_refs.cpp
    src/index/file_now.cpp
    src/index/file_tables.cpp
    src/index/files_ahead.cpp
    src/index/elixir_aliases.cpp
    src/index/elixir_files.cpp
    src/index/known_words.cpp
    src/index/module_meanings.cpp
    src/index/module_places.cpp
    src/index/module_spellings.cpp
    src/index/history.cpp
    src/index/history_parse.cpp
    src/index/accessor_uses.cpp
    src/index/short_names.cpp
    src/index/taken_names.cpp
    src/index/taken_beside.cpp
    src/index/far_names.cpp
    src/index/seen_packages.cpp
    src/index/type_scopes.cpp
    src/index/declared_names.cpp
    src/index/side_by_side.cpp
    src/index/asked_arity.cpp
    src/index/base_names.cpp
    src/index/called_variables.cpp
    src/index/callers.cpp
    src/index/contracts.cpp
    src/index/own_blocks.cpp
    src/index/impact.cpp
    src/index/gone_definitions.cpp
    src/index/gone_imports.cpp
    src/index/gone_left.cpp
    src/index/gone_uses.cpp
    src/index/graph_packing.cpp
    src/index/handles.cpp
    src/index/index_layout.cpp
    src/index/indexed_rust.cpp
    src/index/fixed_names.cpp
    src/index/new_names.cpp
    src/index/reserved_words.cpp
    src/index/index_snapshot.cpp
    src/index/index_stats.cpp
    src/index/held_files.cpp
    src/index/included_files.cpp
    src/index/live_index.cpp
    src/index/meant_symbol.cpp
    src/index/method_side.cpp
    src/index/name_answers.cpp
    src/index/name_bodies.cpp
    src/index/name_exports.cpp
    src/index/name_abroad.cpp
    src/index/name_pages.cpp
    src/index/handed_out.cpp
    src/index/module_objects.cpp
    src/index/module_values.cpp
    src/index/name_family.cpp
    src/index/name_kin.cpp
    src/index/code_halves.cpp
    src/index/delegates.cpp
    src/index/name_handed_on.cpp
    src/index/python_files.cpp
    src/index/name_attributes.cpp
    src/index/name_modules.cpp
    src/index/name_runs.cpp
    src/index/mutation_safety.cpp
    src/index/mutation_hooks.cpp
    src/index/mutation_targets.cpp
    src/index/name_reasons.cpp
    src/index/attribute_names.cpp
    src/index/mutation_evidence.cpp
    src/index/mutation_swift.cpp
    src/index/mutation_uses.cpp
    src/index/name_bindings.cpp
    src/index/name_clauses.cpp
    src/index/name_definition.cpp
    src/index/name_embedded.cpp
    src/index/name_members.cpp
    src/index/name_checked.cpp
    src/index/name_places.cpp
    src/index/name_prefixes.cpp
    src/index/name_proven.cpp
    src/index/name_subject.cpp
    src/index/name_syntax.cpp
    src/index/code_before.cpp
    src/index/name_tokens.cpp
    src/index/named_files.cpp
    src/index/script_exports.cpp
    src/index/added_definitions.cpp
    src/index/name_type_parameters.cpp
    src/index/name_types.cpp
    src/index/name_owners.cpp
    src/index/name_elixir.cpp
    src/index/name_uses.cpp
    src/index/scanned_files.cpp
    src/index/name_verdict.cpp
    src/index/name_imported.cpp
    src/index/module_file.cpp
    src/index/name_given.cpp
    src/index/name_labels.cpp
    src/index/name_linked.cpp
    src/index/name_renamed.cpp
    src/index/nearest_symbols.cpp
    src/index/open_uses.cpp
    src/index/other_case.cpp
    src/index/own_file.cpp
    src/index/override_uses.cpp
    src/index/path_scope.cpp
    src/index/paths.cpp
    src/index/queries.cpp
    src/index/read_model.cpp
    src/index/read_places.cpp
    src/index/saved_index.cpp
    src/index/recent_trees.cpp
    src/index/reference_sites.cpp
    src/index/single_refs.cpp
    src/index/proven_elsewhere.cpp
    src/index/trusted_sites.cpp
    src/index/protobuf.cpp
    src/index/query_edge.cpp
    src/index/query_graph.cpp
    src/index/repo_map.cpp
    src/index/program_starts.cpp
    src/index/reopened.cpp
    src/index/same_name.cpp
    src/index/scan_misses.cpp
    src/index/scan_progress.cpp
    src/index/scip_import.cpp
    src/index/site_meanings.cpp
    src/index/structural.cpp
    src/index/structural_rules.cpp
    src/index/sure_tests.cpp
    src/index/symbol_diff.cpp
    src/index/symbol_parts.cpp
    src/index/spec_fit.cpp
    src/index/symbol_spec.cpp
    src/index/syntax_answers.cpp
    src/index/syntax_text.cpp
    src/index/far_tests.cpp
    src/index/test_evidence.cpp
    src/index/shape_kin.cpp
    src/index/shapes.cpp
    src/index/through_bases.cpp
    src/index/test_files.cpp
    src/index/trace.cpp
    src/index/trace_function.cpp
    src/index/trace_parse.cpp
    src/index/trace_location.cpp
    src/index/use_lines.cpp
    src/index/whole_sets.cpp
    src/index/workspace_checkpoint.cpp
    src/index/workspace_index.cpp
    src/index/workspace_integrate.cpp
    src/index/workspace_words.cpp
    src/lsp/alike_defs.cpp
    src/lsp/assist.cpp
    src/lsp/built_on.cpp
    src/lsp/callees.cpp
    src/lsp/calls.cpp
    src/lsp/calls_written.cpp
    src/lsp/compared.cpp
    src/lsp/completion.cpp
    src/lsp/def_like.cpp
    src/lsp/diagnostics.cpp
    src/lsp/diagnostics_report.cpp
    src/lsp/documents.cpp
    src/lsp/extensions.cpp
    src/lsp/file_renames.cpp
    src/lsp/files_now.cpp
    src/lsp/folders.cpp
    src/lsp/hierarchy.cpp
    src/lsp/highlight.cpp
    src/lsp/import_names.cpp
    src/lsp/imported.cpp
    src/lsp/in_sight.cpp
    src/lsp/included_files.cpp
    src/lsp/imported_python.cpp
    src/lsp/implementations.cpp
    src/lsp/index_backend.cpp
    src/lsp/kinds.cpp
    src/lsp/led_files.cpp
    src/lsp/links.cpp
    src/lsp/locals.cpp
    src/lsp/looks.cpp
    src/lsp/may_mean.cpp
    src/lsp/members.cpp
    src/lsp/module_exports.cpp
    src/lsp/navigation.cpp
    src/lsp/navigation_methods.cpp
    src/lsp/other_folders.cpp
    src/lsp/other_names.cpp
    src/lsp/owners.cpp
    src/lsp/owners_imported.cpp
    src/lsp/patterns.cpp
    src/lsp/still_calls.cpp
    src/lsp/told_apart.cpp
    src/lsp/type_imports.cpp
    src/lsp/type_imports_jvm.cpp
    src/lsp/receivers.cpp
    src/lsp/references.cpp
    src/lsp/resolve.cpp
    src/lsp/rust_traits.cpp
    src/lsp/rename.cpp
    src/lsp/rename_callers.cpp
    src/lsp/rename_family.cpp
    src/lsp/rename_labels.cpp
    src/lsp/rename_macros.cpp
    src/lsp/rename_modules.cpp
    src/lsp/rename_own_file.cpp
    src/lsp/rename_local.cpp
    src/lsp/rename_refusals.cpp
    src/lsp/rename_short.cpp
    src/lsp/rename_sites.cpp
    src/lsp/rename_taken.cpp
    src/lsp/renamed_here.cpp
    src/lsp/rename_target.cpp
    src/lsp/rename_unseen.cpp
    src/lsp/renamed_defs.cpp
    src/lsp/semantic_tokens.cpp
    src/lsp/service.cpp
    src/lsp/syntax.cpp
    src/lsp/typed_kin.cpp
    src/lsp/types.cpp
    src/lsp/unsaved.cpp
    src/lsp/unsaved_documents.cpp
    src/lsp/unsaved_uses.cpp
    src/lsp/uses_of_many.cpp
    src/lsp/wire.cpp
    src/lsp/workspace_edit.cpp
    src/mcp/code_tools.cpp
    src/mcp/tool_env.cpp
    src/mcp/tools/bounded_lists.cpp
    src/mcp/tools/broken_definitions.cpp
    src/mcp/tools/carried_files.cpp
    src/mcp/tools/changes.cpp
    src/mcp/tools/common.cpp
    src/mcp/tools/edit_symbol.cpp
    src/mcp/tools/explore.cpp
    src/mcp/tools/explore_blast.cpp
    src/mcp/tools/explore_files.cpp
    src/mcp/tools/explore_sites.cpp
    src/mcp/tools/explore_source.cpp
    src/mcp/tools/impact.cpp
    src/mcp/tools/impact_lists.cpp
    src/mcp/tools/impact_tests.cpp
    src/mcp/tools/kept_edits.cpp
    src/mcp/tools/map.cpp
    src/mcp/tools/move_notes.cpp
    src/mcp/tools/move_outcome.cpp
    src/mcp/tools/move_path.cpp
    src/mcp/tools/path.cpp
    src/mcp/tools/relations.cpp
    src/mcp/tools/relations_walk.cpp
    src/mcp/tools/rename.cpp
    src/mcp/tools/rename_accessors.cpp
    src/mcp/tools/rename_otherwise.cpp
    src/mcp/tools/rename_own_file.cpp
    src/mcp/tools/rename_path.cpp
    src/mcp/tools/rename_family.cpp
    src/mcp/tools/rename_hand_outs.cpp
    src/mcp/tools/rename_modules.cpp
    src/mcp/tools/rename_sites.cpp
    src/mcp/tools/refuse_unseen.cpp
    src/mcp/tools/rename_symbol.cpp
    src/mcp/tools/rename_taken.cpp
    src/mcp/tools/search.cpp
    src/mcp/tools/settle.cpp
    src/mcp/tools/stopped_move.cpp
    src/mcp/tools/structural_search.cpp
    src/mcp/tools/symbol_edit.cpp
    src/mcp/tools/symbol.cpp
    src/mcp/tools/trace.cpp
    src/mcp/tools/unreadable.cpp
    src/mcp/tools/write_plan.cpp
    src/render/affected.cpp
    src/render/answers.cpp
    src/render/edge_notes.cpp
    src/render/budget.cpp
    src/render/choices.cpp
    src/render/gone.cpp
    src/render/left_out.cpp
    src/render/source_block.cpp
    src/render/stats.cpp
    src/render/tests.cpp
    src/render/text_frame.cpp
    src/render/uses.cpp
    src/report/redactor.cpp
    src/report/report.cpp
    src/session/cache_writer.cpp
    src/session/change_log.cpp
    src/session/demand.cpp
    src/session/demand_scan.cpp
    src/session/federation.cpp
    src/session/host_publish.cpp
    src/session/host_requests.cpp
    src/session/host_cache.cpp
    src/session/host_memory.cpp
    src/session/host_state.cpp
    src/session/index_slots.cpp
    src/session/memory_budget.cpp
    src/session/serve_settings.cpp
    src/session/session.cpp
    src/session/workspace_host.cpp
    src/session/workspace_languages.cpp
    src/session/workspace_registry.cpp)
add_library(ulsp::index ALIAS ulsp_index)
target_include_directories(ulsp_index PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(ulsp_index
    PUBLIC  ulsp::engine ulsp::analysis
    PRIVATE ulsp_warnings ulsp_sanitizers vendor::zstd vendor::sqlite)
ulsp_precompile(ulsp_index
    algorithm chrono filesystem format functional map string string_view unordered_map vector
    engine/index/index_snapshot.hpp)
if(WIN32)
    target_sources(ulsp_index PRIVATE src/cache/marker_win.cpp)
    target_link_libraries(ulsp_index PRIVATE ntdll)
else()
    target_sources(ulsp_index PRIVATE src/cache/marker_posix.cpp)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_sources(ulsp_index PRIVATE src/cache/marker_nfs_linux.cpp
                                         src/cache/marker_prepare_linux.cpp)
    endif()
endif()

# ulsp_daemon — the serving layer over ulsp_index (plan 101 slice 16, ADR 0015):
# a connection's protocol front-end (session/front_end), and the shared per-user
# daemon, its shim and the `ulsp` entry (daemon/). Both binaries link it.
add_library(ulsp_daemon
    src/daemon/cache_sweeper.cpp
    src/daemon/descriptor_limit.cpp
    src/daemon/entry.cpp
    src/daemon/footprint.cpp
    src/daemon/protocol.cpp
    src/daemon/pump.cpp
    src/daemon/relay.cpp
    src/daemon/server.cpp
    src/daemon/service.cpp
    src/daemon/sessions.cpp
    src/daemon/shim.cpp
    src/daemon/socket.cpp
    src/daemon/socket_activation.cpp
    src/daemon/socket_posix.cpp
    src/daemon/socket_win.cpp
    src/daemon/spawn.cpp
    src/session/front_end.cpp)
add_library(ulsp::daemon ALIAS ulsp_daemon)
target_include_directories(ulsp_daemon PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

# The unit files `ulsp service install` writes are packaging/'s, compiled in as
# string constants (one source: what the repo ships is what install writes).
# Configure-time, like the plugin table; rewritten only when content changed.
set(_service_templates
    systemd_socket  "${PROJECT_SOURCE_DIR}/packaging/systemd/ulsp.socket"
    systemd_service "${PROJECT_SOURCE_DIR}/packaging/systemd/ulsp.service"
    launchd_plist   "${PROJECT_SOURCE_DIR}/packaging/launchd/ai.developerz.ulsp.plist")
set(_service_inc "// Generated by engine/CMakeLists.txt from packaging/. Do not edit.\n#include <string_view>\nnamespace ulsp::daemon::templates {\n")
while(_service_templates)
    list(POP_FRONT _service_templates _name _file)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_file}")
    file(READ "${_file}" _content)
    string(APPEND _service_inc
        "inline constexpr std::string_view ${_name} = R\"ulsp_unit(${_content})ulsp_unit\";\n")
endwhile()
string(APPEND _service_inc "} // namespace ulsp::daemon::templates\n")
set(_service_gen "${CMAKE_CURRENT_BINARY_DIR}/generated/daemon")
file(WRITE "${_service_gen}/service_templates.inc.new" "${_service_inc}")
configure_file("${_service_gen}/service_templates.inc.new" "${_service_gen}/service_templates.inc"
    COPYONLY)
target_include_directories(ulsp_daemon PRIVATE "${_service_gen}")
target_link_libraries(ulsp_daemon
    PUBLIC  ulsp::index
    PRIVATE ulsp_warnings ulsp_sanitizers vendor::asio)
if(WIN32)
    target_link_libraries(ulsp_daemon PRIVATE advapi32)
endif()

foreach(_target ulsp_index ulsp_install ulsp_update ulsp_daemon)
    ulsp_small_where_cold(${_target})
endforeach()
