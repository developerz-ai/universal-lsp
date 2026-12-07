ulsp_add_test(engine_lsp_server_test
    SOURCES lsp_server_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)
