# `ulsp update` (ADR 0016). The network suites talk only to a loopback
# fixture server (fixture_server.hpp); nothing here reaches the internet.
ulsp_add_test(engine_update_wire_test
    SOURCES http_wire_test.cpp
    LINK    ulsp::update)

ulsp_add_test(engine_update_verify_test
    SOURCES verify_test.cpp
    LINK    ulsp::update vendor::mbedtls vendor::monocypher vendor::tinf)
target_compile_definitions(engine_update_verify_test PRIVATE
    ULSP_UPDATE_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")

ulsp_add_test(engine_update_archive_test
    SOURCES archive_test.cpp
    LINK    ulsp::update vendor::mbedtls vendor::monocypher vendor::tinf)

ulsp_add_test(engine_update_release_test
    SOURCES release_test.cpp
    LINK    ulsp::update)

ulsp_add_test(engine_update_local_test
    SOURCES local_test.cpp
    LINK    ulsp::update)

ulsp_add_test(engine_update_command_test
    SOURCES command_test.cpp
    LINK    ulsp::update)

# The binary of a release, for the suites that install one: `ulsp update` runs it.
add_executable(update_release_stub release_stub.cpp)
target_link_libraries(update_release_stub PRIVATE ulsp_warnings)

ulsp_add_test(engine_update_flow_test
    SOURCES self_update_test.cpp
    LINK    ulsp::update vendor::mbedtls vendor::monocypher vendor::tinf vendor::asio
    LABELS  concurrency
    ISOLATED "its tests set the environment and replace stdin")
target_compile_definitions(engine_update_flow_test PRIVATE
    ULSP_RELEASE_STUB="$<TARGET_FILE:update_release_stub>")
add_dependencies(engine_update_flow_test update_release_stub)
