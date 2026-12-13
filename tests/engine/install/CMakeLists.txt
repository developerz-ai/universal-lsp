# `ulsp install --client` / `uninstall`: the editors, and the byte-identical
# round trip against a throwaway home directory.
ulsp_add_test(engine_install_edit_test
    SOURCES edit_test.cpp
    LINK    ulsp::install)

ulsp_add_test(engine_install_test
    SOURCES installer_test.cpp installer_recovery_test.cpp installer_ownership_test.cpp
            installer_interruption_test.cpp installer_umask_test.cpp config_publication_test.cpp
    LINK    ulsp::install)
target_include_directories(engine_install_test PRIVATE ${PROJECT_SOURCE_DIR}/engine/src)
