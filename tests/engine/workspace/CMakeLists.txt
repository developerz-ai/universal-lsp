# Workspace walk, ignore, hash, watch, debounce, settle (plan 101 slice 08).

ulsp_add_test(engine_toml_lite_test
    SOURCES toml_lite_test.cpp
    LINK    ulsp::engine)
# toml_lite is engine-private (engine/src/workspace/); its test reaches in.
target_include_directories(engine_toml_lite_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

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

ulsp_add_test(engine_walker_perf_test
    SOURCES walker_perf_test.cpp
    LINK    ulsp::engine
    LABELS  integration concurrency)

ulsp_add_test(engine_debounce_test
    SOURCES debounce_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_file_table_test
    SOURCES file_table_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)

ulsp_add_test(engine_settle_test
    SOURCES settle_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_workspace_test
    SOURCES workspace_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    ulsp_add_test(engine_inotify_test
        SOURCES inotify_test.cpp
        LINK    ulsp::engine
        LABELS  integration concurrency)
endif()
