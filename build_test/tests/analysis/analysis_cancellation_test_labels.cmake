if(DEFINED analysis_cancellation_test_TESTS)
  set_tests_properties(${analysis_cancellation_test_TESTS} PROPERTIES LABELS "unit;concurrency")
endif()
