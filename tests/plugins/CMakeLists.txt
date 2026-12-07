# Per-language golden-file suites land with each plugin (plan 101 slices 18-19).
# Shape: feed plugins/<lang>/ a sample file, assert the produced scope tree,
# highlight ranges and diagnostics equal a checked-in expected output.

ulsp_add_test(plugins_official_test
    SOURCES official_plugins_test.cpp
    LINK    ulsp::engine ulsp::analysis)
