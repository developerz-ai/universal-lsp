ulsp_add_test(engine_position_test
    LISTED_CASES
    SOURCES position_test.cpp round_trip_test.cpp
    LINK    ulsp::engine)

ulsp_add_test(engine_line_index_test
    SOURCES line_index_test.cpp
    LINK    ulsp::engine)
