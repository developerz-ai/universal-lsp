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
if(WIN32)
    target_link_libraries(engine_update_local_test PRIVATE advapi32)
endif()

ulsp_add_test(engine_update_policy_test
    SOURCES auto_policy_test.cpp
    LINK    ulsp::update)

ulsp_add_test(engine_update_state_test
    SOURCES state_test.cpp
    LINK    ulsp::update
    LABELS  concurrency)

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

ulsp_add_test(engine_update_auto_test
    SOURCES auto_update_test.cpp
    LINK    ulsp::update vendor::mbedtls vendor::monocypher vendor::tinf vendor::asio
    LABELS  concurrency
    ISOLATED "its tests set the environment")
target_compile_definitions(engine_update_auto_test PRIVATE
    ULSP_RELEASE_STUB="$<TARGET_FILE:update_release_stub>")
add_dependencies(engine_update_auto_test update_release_stub)

# A ulsp of another version than this build's. The version is one function of the engine, and
# the program's own definition stands before that of a library it is linked with, shared or not.
# Apple's linker binds a shared library to the one it was linked with: there the program has the
# daemon, which says the version to its clients, in itself.
add_executable(update_old_ulsp old_ulsp.cpp)
target_link_libraries(update_old_ulsp PRIVATE ulsp::update vendor::mbedtls vendor::monocypher
    vendor::tinf ulsp_warnings ulsp_sanitizers)
if(APPLE AND BUILD_SHARED_LIBS)
    get_target_property(_daemon_sources ulsp_daemon SOURCES)
    list(TRANSFORM _daemon_sources PREPEND "${PROJECT_SOURCE_DIR}/engine/")
    target_sources(update_old_ulsp PRIVATE ${_daemon_sources})
    target_include_directories(update_old_ulsp PRIVATE
        $<TARGET_PROPERTY:ulsp_daemon,INCLUDE_DIRECTORIES>)
    target_link_libraries(update_old_ulsp PRIVATE ulsp::index vendor::asio)
else()
    target_link_libraries(update_old_ulsp PRIVATE ulsp::daemon)
endif()

# Sessions of an installed ulsp that updates itself to the one just built. Not in `ulsp`'s own
# suites: it is a development build, which never does.
ulsp_add_test(engine_update_session_test
    SOURCES session_test.cpp
    LINK    ulsp::daemon ulsp::update vendor::mbedtls vendor::monocypher vendor::tinf vendor::asio
    LABELS  integration concurrency)
target_compile_definitions(engine_update_session_test PRIVATE
    ULSP_BINARY="$<TARGET_FILE:ulsp>"
    ULSP_OLD="$<TARGET_FILE:update_old_ulsp>"
    ULSP_RELEASE_STUB="$<TARGET_FILE:update_release_stub>")
target_include_directories(engine_update_session_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
add_dependencies(engine_update_session_test ulsp update_old_ulsp update_release_stub)
