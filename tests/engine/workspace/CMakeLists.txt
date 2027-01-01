# Workspace walk, ignore, hash, watch, debounce, settle (plan 101 slice 08).

ulsp_add_test(engine_toml_lite_test
    SOURCES toml_lite_test.cpp
    LINK    ulsp::engine)
# toml_lite is engine-private (engine/src/workspace/); its test reaches in.
target_include_directories(engine_toml_lite_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

# engine-private: engine/src/workspace/
ulsp_add_test(engine_read_text_test
    SOURCES read_text_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)
target_include_directories(engine_read_text_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

ulsp_add_test(engine_config_test
    SOURCES config_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_gitignore_test
    SOURCES gitignore_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_gitignore_golden_test
    SOURCES gitignore_golden_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)
target_compile_definitions(engine_gitignore_golden_test PRIVATE
    ULSP_GITIGNORE_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/gitignore")

# The matcher asked directly for the corners the *-edges goldens hold.
ulsp_add_test(engine_gitignore_edges_test
    SOURCES gitignore_edges_test.cpp
    LINK    ulsp::engine)

# `.git/index` as real git wrote it (scripts/fixtures/git-index.ts), and damaged.
ulsp_add_test(engine_git_index_test
    SOURCES git_index_test.cpp
    LINK    ulsp::engine)
target_compile_definitions(engine_git_index_test PRIVATE
    ULSP_GIT_INDEX_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/git-index")

# What git tracks against what a directory's name says, through a live workspace.
ulsp_add_test(engine_left_out_test
    SOURCES left_out_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)

ulsp_add_test(engine_worktree_test
    SOURCES worktree_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_walker_test
    SOURCES walker_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)
if(WIN32)
    target_link_libraries(engine_walker_test PRIVATE advapi32)
endif()

ulsp_add_test(engine_find_directories_test
    SOURCES find_directories_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)
target_include_directories(engine_find_directories_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

ulsp_add_test(engine_walker_links_test
    SOURCES walker_links_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)

ulsp_add_test(engine_walker_perf_test
    SOURCES walker_perf_test.cpp
    LINK    ulsp::engine
    LABELS  integration concurrency)

ulsp_add_test(engine_debounce_test
    SOURCES debounce_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_file_table_test
    SOURCES file_table_test.cpp racy_clean_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)
# engine-private: engine/src/workspace/
target_include_directories(engine_file_table_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

ulsp_add_test(engine_settle_test
    SOURCES settle_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_workspace_test
    SOURCES workspace_test.cpp unlisted_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)

# On every system: a case-only rename goes wrong where the volume ignores case (macOS, Windows).
ulsp_add_test(engine_stored_names_test
    SOURCES stored_names_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)
# engine-private: engine/src/workspace/
target_include_directories(engine_stored_names_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

# When a second look proves that a file is what was indexed, and when it must not.
ulsp_add_test(engine_look_again_test
    SOURCES look_again_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)
target_include_directories(engine_look_again_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

# The builtin language registry is built by the first workspace that loads, not by
# the process that hosts it (session/, docs/engine/performance.md "Lazy loading").
ulsp_add_test(engine_lazy_languages_test
    SOURCES lazy_languages_test.cpp
    LINK    ulsp::index
    LABELS  concurrency
    ISOLATED "its tests count what a process loads, from nothing")

# Skipped files leave a record; a directory is watched before it is listed.
ulsp_add_test(engine_workspace_audit_test
    SOURCES workspace_audit_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)

# `ulsp.toml` edited under an open workspace.
ulsp_add_test(engine_workspace_config_test
    SOURCES workspace_config_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)

# A degraded watcher in the log and in `status` (session/), through a real host.
ulsp_add_test(engine_watch_health_test
    SOURCES watch_health_test.cpp
    LINK    ulsp::daemon
    LABELS  integration concurrency)

# The kernel's own feed, whichever it is here.
ulsp_add_test(engine_native_watcher_test
    SOURCES native_watcher_test.cpp
    LINK    ulsp::engine
    LABELS  integration concurrency)

# A write under `.git/` that means "rescan" (watch/vcs_state.hpp), kernel faked.
ulsp_add_test(engine_vcs_state_test
    SOURCES vcs_state_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)

if(NOT WIN32)
    ulsp_add_test(engine_marker_dir_test
        SOURCES marker_dir_test.cpp
        LINK    ulsp::engine)
    target_include_directories(engine_marker_dir_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
endif()

# A case-only rename must leave only the on-disk spelling resolvable. This is a
# bug on case-insensitive volumes (macOS APFS, Windows NTFS), so the guard runs
# on every platform, outside the Linux-only inotify block below.
ulsp_add_test(engine_stat_path_case_test
    SOURCES stat_path_case_test.cpp
    LINK    ulsp::engine)
# dir_reader.hpp is engine-private (engine/src/workspace/); its test reaches in.
target_include_directories(engine_stat_path_case_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    ulsp_add_test(engine_inotify_test
        SOURCES inotify_test.cpp
        LINK    ulsp::engine
        LABELS  integration concurrency)
    # engine-private: engine/src/watch/
    target_include_directories(engine_inotify_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
    # Overflow, a checkout, atomic saves, renames: the real kernel feed.
    ulsp_add_test(engine_inotify_bursts_test
        SOURCES inotify_bursts_test.cpp
        LINK    ulsp::engine
        LABELS  integration concurrency)
endif()
