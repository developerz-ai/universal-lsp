# Crash files (docs/engine/crash-reports.md): the parts in-process, then real crashes
# of a child process — a probe that crashes on request, and the `ulsp` binary itself.
ulsp_add_test(engine_crash_record_test
    SOURCES record_test.cpp
    LINK    ulsp::engine)
target_include_directories(engine_crash_record_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

# A sanitizer build installs no crash handler: there is nothing to crash there.
# Windows has its own handler and no fork: not covered by these two.
if(NOT WIN32 AND ULSP_SANITIZE STREQUAL "OFF")
    add_executable(crash_probe probe.cpp)
    target_link_libraries(crash_probe PRIVATE ulsp::engine ulsp_warnings)
    target_include_directories(crash_probe PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
    ulsp_add_test(engine_crash_handler_test
        SOURCES handler_test.cpp
        LINK    ulsp::engine
        LABELS  integration)
    target_compile_definitions(engine_crash_handler_test PRIVATE
        CRASH_PROBE="$<TARGET_FILE:crash_probe>")
    add_dependencies(engine_crash_handler_test crash_probe)

    ulsp_add_test(engine_crash_binary_test
        SOURCES binary_test.cpp
        LINK    ulsp::daemon vendor::asio
        LABELS  integration concurrency)
    target_compile_definitions(engine_crash_binary_test PRIVATE ULSP_BINARY="$<TARGET_FILE:ulsp>")
    target_include_directories(engine_crash_binary_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
    add_dependencies(engine_crash_binary_test ulsp)
endif()
