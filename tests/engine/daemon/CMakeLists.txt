# The serving layer (plan 101 slice 16, ADR 0015): the registry and its hosts
# in-process, then the `ulsp` binary as processes — daemon, shims, runners.
ulsp_add_test(engine_daemon_units_test
    SOURCES units_test.cpp
    LINK    ulsp::daemon)

ulsp_add_test(engine_daemon_registry_test
    SOURCES registry_test.cpp
    LINK    ulsp::daemon
    LABELS  integration concurrency)

foreach(suite daemon_process runner_process)
    ulsp_add_test(engine_${suite}_test
        SOURCES ${suite}_test.cpp
        LINK    ulsp::daemon
        LABELS  integration concurrency)
    target_compile_definitions(engine_${suite}_test PRIVATE ULSP_BINARY="$<TARGET_FILE:ulsp>")
    add_dependencies(engine_${suite}_test ulsp)
endforeach()
