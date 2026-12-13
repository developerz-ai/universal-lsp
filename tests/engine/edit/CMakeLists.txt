# The write tools' file replacement (edit::atomic_write) on a real filesystem.
ulsp_add_test(engine_atomic_write_test
    SOURCES atomic_write_test.cpp
    LINK    ulsp::index)
