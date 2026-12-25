ulsp_add_test(engine_json_test
    SOURCES json_test.cpp session_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_dispatcher_test
    SOURCES dispatcher_test.cpp dispatcher_ahead_test.cpp dispatcher_limits_test.cpp
            dispatcher_shared_test.cpp message_order_test.cpp
    LINK    ulsp::engine
    LABELS  concurrency)
