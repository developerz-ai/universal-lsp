ulsp_add_test(engine_framing_test
    SOURCES framing_test.cpp
    LINK    ulsp::engine)

if(NOT WIN32)
    ulsp_add_test(engine_session_test
        SOURCES session_test.cpp
        LINK    ulsp::engine
        LABELS  concurrency)
endif()
