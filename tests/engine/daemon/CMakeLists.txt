# The serving layer (plan 101 slice 16, ADR 0015): the registry and its hosts
# in-process, then the `ulsp` binary as processes — daemon, shims, runners.
ulsp_add_test(engine_daemon_local_stream_test
    SOURCES local_stream_test.cpp stream_connection_test.cpp
    LINK    ulsp::daemon vendor::asio
    ISOLATED "its tests set XDG_RUNTIME_DIR, the descriptor limit and what SIGPIPE does")
target_include_directories(engine_daemon_local_stream_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

# What the shim makes of what each side says.
ulsp_add_test(engine_daemon_relay_test
    SOURCES relay_test.cpp
    LINK    ulsp::daemon vendor::asio)
target_include_directories(engine_daemon_relay_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

# Its threads, over pipes and socket pairs, which Windows has none of.
if(NOT WIN32)
    ulsp_add_test(engine_daemon_pump_test
        SOURCES pump_test.cpp
        LINK    ulsp::daemon vendor::asio
        LABELS  concurrency
        ISOLATED "its tests ignore SIGPIPE and count on which descriptor is the next")
    target_include_directories(engine_daemon_pump_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
endif()

ulsp_add_test(engine_daemon_handler_failure_test
    SOURCES handler_failure_test.cpp
    LINK    ulsp::daemon vendor::asio)
target_include_directories(engine_daemon_handler_failure_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

ulsp_add_test(engine_daemon_cache_sweeper_test
    SOURCES cache_sweeper_test.cpp
    LINK    ulsp::daemon
    LABELS  concurrency)
target_include_directories(engine_daemon_cache_sweeper_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

# The server in this process, so that a test holds what a worker of it waits for.
ulsp_add_test(engine_daemon_server_test
    SOURCES server_test.cpp
    LINK    ulsp::daemon vendor::asio
    LABELS  integration concurrency
    ISOLATED "its tests raise SIGTERM and set the thread limit")
target_include_directories(engine_daemon_server_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

ulsp_add_test(engine_daemon_demand_test
    SOURCES demand_test.cpp
    LINK    ulsp::daemon)

ulsp_add_test(engine_daemon_units_test
    SOURCES units_test.cpp
    LINK    ulsp::daemon)

# Windows does not have systemd/launchd units or the POSIX notify socket.
if(NOT WIN32)
    ulsp_add_test(engine_daemon_service_test
        SOURCES service_test.cpp
        LINK    ulsp::daemon vendor::asio
        ISOLATED "its tests set the environment")
    target_compile_definitions(engine_daemon_service_test PRIVATE ULSP_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
    target_include_directories(engine_daemon_service_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
endif()

# PROCESSORS 4: the pathological-workspace test sizes its pool to every core and
# settles 3000 files against a 60 s deadline. Under ASan, beside three other
# suites on a 4-core runner, that settle overran the deadline.
ulsp_add_test(engine_daemon_registry_test
    SOURCES    registry_test.cpp
    LINK       ulsp::daemon
    LABELS     integration concurrency
    PROCESSORS 4)

# A worktree served from another checkout's index before it has one.
ulsp_add_test(engine_daemon_worktree_base_test
    SOURCES worktree_base_test.cpp
    LINK    ulsp::daemon
    LABELS  integration concurrency)

# Load, edit, evict, again: every descriptor a cycle took comes back (#345). It counts
# file descriptors, which Windows has none of.
if(NOT WIN32)
    ulsp_add_test(engine_daemon_descriptors_test
        SOURCES descriptors_test.cpp
        LINK    ulsp::daemon
        LABELS  integration)
endif()

# Idle offload in-process, on a fake clock (docs/engine/daemon.md, "Idle offload").
ulsp_add_test(engine_daemon_offload_test
    SOURCES offload_test.cpp
    LINK    ulsp::daemon
    LABELS  integration concurrency)

# Answers hold every write made before the request, on the real watcher.
ulsp_add_test(engine_daemon_fresh_answers_test
    SOURCES fresh_answers_test.cpp
    LINK    ulsp::daemon
    LABELS  integration concurrency)
target_include_directories(engine_daemon_fresh_answers_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

# A reader whose writer's checkpoints it cannot read: an old daemon after an upgrade.
ulsp_add_test(engine_daemon_unreadable_writer_test
    SOURCES unreadable_writer_test.cpp
    LINK    ulsp::daemon
    LABELS  integration concurrency)

# A cache directory that is deleted while a daemon uses it.
ulsp_add_test(engine_daemon_deleted_cache_test
    SOURCES deleted_cache_test.cpp
    LINK    ulsp::daemon
    LABELS  integration concurrency)

# What a workspace says in the daemon's log.
ulsp_add_test(engine_daemon_host_log_test
    SOURCES host_log_test.cpp
    LINK    ulsp::daemon
    LABELS  integration concurrency)

# What a loaded workspace does while nothing happens.
ulsp_add_test(engine_daemon_quiet_host_test
    SOURCES quiet_host_test.cpp
    LINK    ulsp::daemon
    LABELS  integration concurrency)

# What an answer the deadline cut short says, and what no request waits for.
ulsp_add_test(engine_daemon_stale_answers_test
    SOURCES stale_answers_test.cpp
    LINK    ulsp::daemon
    LABELS  integration concurrency)

# A repository that is deleted and made again under an open session: the watch of Linux.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    ulsp_add_test(engine_daemon_root_returns_test
        SOURCES root_returns_test.cpp
        LINK    ulsp::daemon
        LABELS  integration concurrency)
endif()

# What one save costs a host, phase by phase (not a ctest: see its header).
if(NOT WIN32)
    add_executable(engine_save_bench save_bench.cpp)
    target_link_libraries(engine_save_bench PRIVATE ulsp::daemon ulsp_warnings ulsp_sanitizers)
endif()

# The cap on bulk indexing across workspaces (engine/session/index_slots.hpp).
ulsp_add_test(engine_daemon_index_slots_test
    SOURCES index_slots_test.cpp
    LINK    ulsp::daemon
    LABELS  integration concurrency)

# What a workspace frees goes back whichever thread allocated it, counted by replacing the
# global allocator and mi_collect (which heap.cpp does not call on Windows).
if(NOT WIN32)
    ulsp_add_test(engine_daemon_returned_memory_test
        SOURCES returned_memory_test.cpp ../perf/heap_owners.cpp
        LINK    ulsp::daemon
        LABELS  integration)
endif()

# A cache whose entries do not decode, in one of two workspaces (docs/engine/cache.md).
ulsp_add_test(engine_daemon_damaged_cache_test
    SOURCES damaged_cache_test.cpp
    LINK    ulsp::daemon
    LABELS  integration concurrency)

foreach(suite daemon_process daemon_trouble runner_process session_survival)
    ulsp_add_test(engine_${suite}_test
        SOURCES ${suite}_test.cpp
        LINK    ulsp::daemon vendor::asio
        LABELS  integration concurrency)
    target_compile_definitions(engine_${suite}_test PRIVATE ULSP_BINARY="$<TARGET_FILE:ulsp>")
    target_include_directories(engine_${suite}_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
    add_dependencies(engine_${suite}_test ulsp)
endforeach()
# Read in the daemon's /proc.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    ulsp_add_test(engine_descriptor_limit_test
        SOURCES descriptor_limit_test.cpp
        LINK    ulsp::daemon vendor::asio
        LABELS  integration
        ISOLATED "it lowers its own limit on open files, which the daemon starts with")
    target_compile_definitions(engine_descriptor_limit_test PRIVATE
        ULSP_BINARY="$<TARGET_FILE:ulsp>")
    target_include_directories(engine_descriptor_limit_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
    add_dependencies(engine_descriptor_limit_test ulsp)
endif()
# `ulsp daemon status|stats|stop --json` against docs/engine/cli-json.md.
target_sources(engine_daemon_process_test PRIVATE ../contract/json_page.cpp)
target_compile_definitions(engine_daemon_process_test PRIVATE
    ULSP_CLI_JSON_DOC="${PROJECT_SOURCE_DIR}/docs/engine/cli-json.md")

# PROCESSORS 4: sixteen shims and their daemon are seventeen sanitized `ulsp`
# processes started at once, which ctest would count as one slot. Beside the
# other process suites on a 4-core ASan runner the daemon then took ~18 s to
# listen — past the shim's 10 s spawn wait — and failed all three suites.
ulsp_add_test(engine_daemon_spawn_race_test
    SOURCES    spawn_race_test.cpp
    LINK       ulsp::daemon vendor::asio
    LABELS     integration concurrency
    PROCESSORS 4)
target_compile_definitions(engine_daemon_spawn_race_test PRIVATE ULSP_BINARY="$<TARGET_FILE:ulsp>")
target_include_directories(engine_daemon_spawn_race_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
add_dependencies(engine_daemon_spawn_race_test ulsp)

# The footprint and activation probes below read /proc and inotify descriptors and
# hand over sockets the way systemd does: Linux has those, macOS and Windows do not.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
# The idle budget (docs/engine/daemon.md, "Resource footprint"): reads the
# daemon's /proc over two real 2.5 s quiet windows, so ~8 s (exempt from the
# per-test budget by name: scripts/lib/test-budget.ts). Its RSS bound is skipped
# under a sanitizer, whose shadow memory is anonymous RSS of its own.
ulsp_add_test(engine_daemon_idle_test
    SOURCES idle_test.cpp
    LINK    ulsp::daemon vendor::asio
    LABELS  integration concurrency)
if(ULSP_SANITIZE STREQUAL "OFF")
    set(_idle_sanitized 0)
else()
    set(_idle_sanitized 1)
endif()
target_compile_definitions(engine_daemon_idle_test PRIVATE
    ULSP_BINARY="$<TARGET_FILE:ulsp>" ULSP_TEST_SANITIZED=${_idle_sanitized})
target_include_directories(engine_daemon_idle_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
add_dependencies(engine_daemon_idle_test ulsp)
endif()
