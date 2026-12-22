ulsp_add_test(engine_error_test
    SOURCES error_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_owned_file_test
    SOURCES owned_file_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_arena_test
    SOURCES arena_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_handles_test
    SOURCES handles_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_stdio_test
    SOURCES stdio_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_pool_test
    SOURCES pool_test.cpp interactive_pool_test.cpp sizing_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)

ulsp_add_test(engine_fair_queue_test
    SOURCES fair_queue_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_cancel_test
    SOURCES cancel_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_strand_test
    SOURCES strand_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)

ulsp_add_test(engine_snapshot_test
    SOURCES snapshot_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)

ulsp_add_test(engine_mapped_file_test
    SOURCES mapped_file_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_log_test
    SOURCES log_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_metrics_test
    SOURCES metrics_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)

ulsp_add_test(engine_cow_array_test
    SOURCES cow_array_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)

ulsp_add_test(engine_private_dir_test
    SOURCES private_dir_test.cpp private_dir_parent_test.cpp
    LINK    ulsp::engine)
target_include_directories(engine_private_dir_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

ulsp_add_test(engine_once_test
    SOURCES once_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)
