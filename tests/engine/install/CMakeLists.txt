# `ulsp install --client` / `uninstall`: the editors, and the byte-identical
# round trip against a throwaway home directory.
ulsp_add_test(engine_install_edit_test
    SOURCES edit_test.cpp toml_scan_test.cpp
    LINK    ulsp::install)
target_include_directories(engine_install_edit_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

ulsp_add_test(engine_install_test
    SOURCES installer_test.cpp installer_recovery_test.cpp installer_ownership_test.cpp
            installer_interruption_test.cpp installer_update_test.cpp installer_umask_test.cpp config_publication_test.cpp
            project_entry_test.cpp config_leftover_test.cpp
    LINK    ulsp::install ulsp::update)
target_include_directories(engine_install_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

# A process that stands still, or is killed, at every step of an edit.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    ulsp_add_test(engine_install_steps_test
        SOURCES config_steps_test.cpp
        LINK    ulsp::install
        ISOLATED "it forks, and has the kernel refuse calls")
    target_include_directories(engine_install_steps_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
endif()

# `ulsp plugin install|update|remove|list|check` (ADR 0018). Archives are built
# in-process; the one suite that speaks HTTP talks to a loopback fixture server.
ulsp_add_test(engine_install_plugin_source_test
    SOURCES plugin_source_test.cpp
    LINK    ulsp::install)

ulsp_add_test(engine_install_plugin_tree_test
    SOURCES plugin_tree_test.cpp
    LINK    ulsp::install ulsp::update vendor::mbedtls vendor::monocypher vendor::tinf)

ulsp_add_test(engine_install_plugin_test
    SOURCES plugin_install_test.cpp plugin_install_batch_test.cpp
    LINK    ulsp::install ulsp::update vendor::mbedtls vendor::monocypher vendor::tinf)

target_include_directories(engine_install_plugin_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)

ulsp_add_test(engine_install_plugin_command_test
    SOURCES plugin_command_test.cpp
    LINK    ulsp::install ulsp::update vendor::mbedtls vendor::monocypher vendor::tinf
            vendor::asio
    LABELS  concurrency)
target_compile_definitions(engine_install_plugin_command_test PRIVATE
    ULSP_PLUGIN_FIXTURES="${PROJECT_SOURCE_DIR}/tests/engine/plugin/fixtures")

# `ulsp update --rollback` over an interrupted install, the built binary end to end.
if(NOT WIN32)
    ulsp_add_test(engine_install_rollback_test
        SOURCES rollback_test.cpp
        LINK    ulsp::install ulsp::update)
    target_compile_definitions(engine_install_rollback_test PRIVATE
        ULSP_BINARY="$<TARGET_FILE:ulsp>")
    target_include_directories(engine_install_rollback_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
    add_dependencies(engine_install_rollback_test ulsp)
endif()
