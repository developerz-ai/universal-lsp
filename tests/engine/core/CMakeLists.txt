ulsp_add_test(engine_error_test
    SOURCES error_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_count_test
    SOURCES count_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_beneath_test
    SOURCES beneath_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_units_test
    SOURCES units_test.cpp file_time_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_utf8_test
    SOURCES utf8_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_move_file_test
    SOURCES move_file_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_owned_file_test
    SOURCES owned_file_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_file_lock_test
    SOURCES file_lock_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency
    ISOLATED "one test sets the handler of a signal")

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
    SOURCES pool_test.cpp interactive_pool_test.cpp sizing_test.cpp cgroup_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)

# Counted in /proc, under a limit on this process.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    ulsp_add_test(engine_thread_limit_test
        SOURCES thread_limit_test.cpp
        LINK    ulsp::engine
        LABELS  concurrency
        ISOLATED "they count the threads of the process and set a limit on them")
endif()

ulsp_add_test(engine_helpers_test
    SOURCES helpers_test.cpp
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

ulsp_add_test(engine_confined_test
    SOURCES confined_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)

ulsp_add_test(engine_snapshot_test
    SOURCES snapshot_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)

ulsp_add_test(engine_mapped_file_test
    SOURCES mapped_file_test.cpp
    LINK    ulsp::engine)
# The hook before each piece that is read, for a save in the middle of one.
target_include_directories(engine_mapped_file_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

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
    LINK    ulsp::engine
    ISOLATED "its tests set the umask")
target_include_directories(engine_private_dir_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

ulsp_add_test(engine_once_test
    SOURCES once_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)
