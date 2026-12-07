ulsp_add_test(engine_mcp_server_test
    SOURCES mcp_server_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)
