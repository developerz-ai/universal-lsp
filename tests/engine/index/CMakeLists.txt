# The integration core and its cache (plan 101 slice 12): WorkspaceIndex end
# to end on a real multi-language fixture, the cache's failure modes, and the
# ulix / codec / Merkle / marker units.
set(_polyglot "${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot")

ulsp_add_test(engine_workspace_index_test
    SOURCES workspace_index_test.cpp
    LINK    ulsp::index
    LABELS  concurrency)
target_compile_definitions(engine_workspace_index_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${_polyglot}")

ulsp_add_test(engine_checkpoint_job_test
    SOURCES checkpoint_job_test.cpp
    LINK    ulsp::index
    LABELS  concurrency)
target_compile_definitions(engine_checkpoint_job_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${_polyglot}")

ulsp_add_test(engine_live_index_test
    SOURCES live_index_test.cpp held_files_test.cpp included_files_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_live_index_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${_polyglot}")

ulsp_add_test(engine_cache_test
    SOURCES cache_test.cpp cache_layout_test.cpp digest_codec_test.cpp facts_codec_test.cpp
            facts_guests_test.cpp facts_using_scope_test.cpp csharp_arity_test.cpp
    LINK    ulsp::index
    LABELS  concurrency)
target_compile_definitions(engine_cache_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}"
    ULSP_REPO_ROOT="${PROJECT_SOURCE_DIR}" ULSP_PLUGIN_SAMPLES="${PROJECT_SOURCE_DIR}/tests/plugins")
target_include_directories(engine_cache_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
if(CMAKE_CROSSCOMPILING)
    set(_cache_emulator "$<TARGET_PROPERTY:engine_cache_test,CROSSCOMPILING_EMULATOR>")
endif()
add_test(NAME ulsp_18_csharp_arity
    COMMAND ${CMAKE_COMMAND} "-DTEST_EXE=$<TARGET_FILE:engine_cache_test>"
        "-DTEST_EMULATOR=${_cache_emulator}"
        -P ${CMAKE_CURRENT_SOURCE_DIR}/csharp_arity_alias.cmake)
set_tests_properties(ulsp_18_csharp_arity PROPERTIES LABELS "engine_cache_test;unit;concurrency")

# A change that shows in neither size nor mtime, from one process to the next.
ulsp_add_test(engine_unseen_change_test
    SOURCES unseen_change_test.cpp
    LINK    ulsp::index
    LABELS  concurrency)
target_compile_definitions(engine_unseen_change_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}")
target_include_directories(engine_unseen_change_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

# A cache that passes its checksums and does not decode (docs/engine/cache.md).
ulsp_add_test(engine_damaged_cache_test
    SOURCES damaged_cache_test.cpp
    LINK    ulsp::index
    LABELS  concurrency)
target_compile_definitions(engine_damaged_cache_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}")

# A cache directory that changes under a running index (docs/engine/cache.md).
ulsp_add_test(engine_lost_cache_test
    SOURCES lost_cache_test.cpp
    LINK    ulsp::index
    LABELS  concurrency)
target_compile_definitions(engine_lost_cache_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}")

# An index killed before its first checkpoint (docs/engine/cache.md).
ulsp_add_test(engine_facts_parts_test
    SOURCES facts_parts_test.cpp
    LINK    ulsp::index
    LABELS  concurrency)
target_compile_definitions(engine_facts_parts_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}")

# Cache hygiene: whose directory is whose, the last-use stamp and the sweep
# (docs/engine/cache.md).
ulsp_add_test(engine_cache_usage_test
    SOURCES cache_usage_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_cache_usage_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}")

ulsp_add_test(engine_cache_sweep_test
    SOURCES cache_sweep_test.cpp cache_location_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_cache_sweep_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}")

# The operating system refusing a checkpoint write (POSIX limits).
if(NOT WIN32)
    ulsp_add_test(engine_cache_failure_test
        SOURCES cache_failure_test.cpp
        LINK    ulsp::index
        ISOLATED "one sets a limit and the handler of a signal")
    target_compile_definitions(engine_cache_failure_test PRIVATE
        ULSP_POLYGLOT_FIXTURE="${_polyglot}")

    # A process killed at every step of one.
    ulsp_add_test(engine_killed_checkpoint_test
        SOURCES killed_checkpoint_test.cpp
        LINK    ulsp::index
        ISOLATED "it forks, which a process with other tests' threads must not")
    target_compile_definitions(engine_killed_checkpoint_test PRIVATE
        ULSP_POLYGLOT_FIXTURE="${_polyglot}")
endif()

# A cache on a disk that does not give a part of it back (docs/engine/cache.md).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    ulsp_add_test(engine_unreadable_cache_test
        SOURCES unreadable_cache_test.cpp
        LINK    ulsp::index
        LABELS  concurrency)
    target_compile_definitions(engine_unreadable_cache_test PRIVATE
        ULSP_POLYGLOT_FIXTURE="${_polyglot}")
    target_include_directories(engine_unreadable_cache_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
endif()

ulsp_add_test(engine_pack_store_test
    SOURCES pack_store_test.cpp
    LINK    ulsp::index)

ulsp_add_test(engine_ulix_test
    SOURCES ulix_test.cpp ulix_container_test.cpp atomic_writer_test.cpp marker_test.cpp
            marker_directory_test.cpp marker_made_directory_test.cpp
    LINK    ulsp::index
    ISOLATED "its tests set the umask and TMPDIR")
target_include_directories(engine_ulix_test PRIVATE "${PROJECT_SOURCE_DIR}/engine/src")

# Single save -> settled, in-process (docs/engine/performance.md: p50 <= 20 ms).
# Not a ctest: timing in a debug or sanitizer build means nothing. From an
# optimised build, on a scratch copy of a corpus (it rewrites <file>):
#   engine_settle_bench <root> <file> [iterations]
add_executable(engine_settle_bench settle_bench.cpp)
target_link_libraries(engine_settle_bench PRIVATE ulsp::index ulsp_warnings ulsp_sanitizers)

# What is found in each file of a project, as a hash: two builds compared, and what cachegrind
# counts (docs/engine/performance.md, "a cold index").
#   engine_extract_bench <root> [<ending>...]
add_executable(engine_extract_bench extract_bench.cpp)
target_link_libraries(engine_extract_bench PRIVATE ulsp::index ulsp_warnings ulsp_sanitizers)

ulsp_add_test(engine_path_test
    SOURCES path_test.cpp path_ends_test.cpp tests_reaching_test.cpp test_evidence_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_path_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}")
target_include_directories(engine_path_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

ulsp_add_test(engine_incremental_test
    SOURCES incremental_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_incremental_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}")
ulsp_add_test(engine_extract_limits_test
    SOURCES extract_limits_test.cpp
    LINK    ulsp::index)
ulsp_add_test(engine_read_race_test
    SOURCES read_race_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_read_race_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}")

# One edit's work in a small and in a large generated workspace, counted.
ulsp_add_test(engine_save_growth_test
    SOURCES save_growth_test.cpp ../perf/counted_alloc.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_save_growth_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}")

# Replaces the global allocator to count bytes per warm-start phase.
ulsp_add_test(engine_memory_test
    SOURCES memory_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_memory_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}")

# Candidate edges in a checkpoint, each distinct set once (docs/engine/cache.md).
ulsp_add_test(engine_candidate_sets_test
    SOURCES candidate_sets_test.cpp
    LINK    ulsp::index)

# A checkpoint's resolutions, kept from the one before (docs/engine/cache.md).
ulsp_add_test(engine_stored_resolutions_test
    SOURCES stored_resolutions_test.cpp
    LINK    ulsp::index)

# A process that takes in one change and ends, again and again.
ulsp_add_test(engine_one_change_test
    SOURCES one_change_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_one_change_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}")

ulsp_add_test(engine_read_model_test
    SOURCES read_model_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_read_model_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}")

# Incremental reparse of re-extracted files (single save -> settled).
ulsp_add_test(engine_recent_trees_test
    SOURCES recent_trees_test.cpp
    LINK    ulsp::index)

# Handle lookup by index, across versions of one lineage.
ulsp_add_test(engine_handle_lookup_test
    SOURCES handle_lookup_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_handle_lookup_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}")

# The tier `status` reports per language, against docs/plugins/languages.md.
ulsp_add_test(engine_language_tier_test
    SOURCES language_tier_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_language_tier_test PRIVATE
    ULSP_REPO_ROOT="${PROJECT_SOURCE_DIR}")

# The agent power queries (plan 101 slice 21): trace, layers, unreferenced, symbol diff.
ulsp_add_test(engine_agent_queries_test
    SOURCES agent_queries_test.cpp cpp_entity_queries_test.cpp def_heads_diff_test.cpp def_shape_test.cpp
            doc_mentions_test.cpp trace_parse_test.cpp trace_names_test.cpp own_blocks_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_agent_queries_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}")

# Uses of a name the index does not explain: what `rename` and every zero read.
# Which symbols a typed spec names, which files a typed path does, and which definitions a
# diff changes.
ulsp_add_test(engine_symbol_spec_test
    LISTED_CASES
    SOURCES symbol_spec_test.cpp meant_symbol_test.cpp nearest_symbols_test.cpp
            path_scope_test.cpp reopened_test.cpp implicit_uses_test.cpp file_answers_test.cpp
            text_scans_test.cpp
    LINK    ulsp::index)
target_include_directories(engine_symbol_spec_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_compile_definitions(engine_symbol_spec_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}")

ulsp_add_test(engine_file_refs_test
    SOURCES file_refs_test.cpp
    LINK    ulsp::index)
target_include_directories(engine_file_refs_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_compile_definitions(engine_file_refs_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}"
    ULSP_ANALYSIS_FIXTURES="${PROJECT_SOURCE_DIR}/tests/analysis/fixtures")

ulsp_add_test(engine_changed_seeds_test
    SOURCES changed_seeds_test.cpp diff_lines_test.cpp
    LINK    ulsp::index)
target_include_directories(engine_changed_seeds_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_compile_definitions(engine_changed_seeds_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}")

ulsp_add_test(engine_name_uses_test
    LISTED_CASES
    SOURCES asked_name_test.cpp asked_words_test.cpp name_guesses_test.cpp name_members_test.cpp
        name_uses_test.cpp name_no_proof_test.cpp name_sites_test.cpp name_scan_limits_test.cpp
        type_name_test.cpp shapes_test.cpp shape_kin_test.cpp name_modules_test.cpp
        module_spellings_test.cpp
        name_imports_test.cpp import_sites_test.cpp imported_definition_test.cpp
        renamed_names_test.cpp name_given_test.cpp other_case_test.cpp lost_module_test.cpp
        open_uses_test.cpp use_lines_test.cpp proven_sites_test.cpp proven_elsewhere_test.cpp
        name_aliases_test.cpp symbol_parts_test.cpp files_ahead_test.cpp name_words_test.cpp
        unread_files_test.cpp
        name_prose_test.cpp
        name_objects_test.cpp name_pages_test.cpp name_saved_test.cpp qualified_uses_test.cpp
        framework_uses_test.cpp accessor_uses_test.cpp name_abroad_test.cpp name_in_programs_test.cpp
        quoted_uses_test.cpp ruby_uses_test.cpp name_family_test.cpp named_programs_test.cpp
        association_users_test.cpp workspace_words_test.cpp taken_names_test.cpp
    LINK    ulsp::index)
target_include_directories(engine_name_uses_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
target_compile_definitions(engine_name_uses_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}"
    ULSP_PLUGIN_SAMPLES="${PROJECT_SOURCE_DIR}/tests/plugins")

# The same scans with their files judged on several threads.
ulsp_add_test(engine_name_threads_test
    SOURCES name_threads_test.cpp
    LINK    ulsp::index
    LABELS  concurrency)
target_compile_definitions(engine_name_threads_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}"
    ULSP_PLUGIN_SAMPLES="${PROJECT_SOURCE_DIR}/tests/plugins")

# What the syntax said of places, which requests share.
ulsp_add_test(engine_read_places_test
    SOURCES read_places_test.cpp
    LINK    ulsp::index
    LABELS  concurrency)
target_include_directories(engine_read_places_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

# Exports (JSONL, GraphML, SCIP) and piped-in history (co-change, blame, profiles).
ulsp_add_test(engine_exports_history_test
    SOURCES exports_history_test.cpp ingested_history_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_exports_history_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}")
target_include_directories(engine_exports_history_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

# Who uses a definition, where the graph has no edge that says it.
ulsp_add_test(engine_callers_test
    SOURCES callers_test.cpp whole_sets_test.cpp affected_limits_test.cpp
    LINK    ulsp::index)
target_compile_definitions(engine_callers_test PRIVATE ULSP_POLYGLOT_FIXTURE="${_polyglot}")
