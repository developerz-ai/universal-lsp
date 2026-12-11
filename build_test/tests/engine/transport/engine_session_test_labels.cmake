if(DEFINED engine_session_test_TESTS)
  set_tests_properties(${engine_session_test_TESTS} PROPERTIES LABELS "unit;concurrency")
endif()
