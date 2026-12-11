if(DEFINED analysis_query_concurrency_test_TESTS)
  set_tests_properties(${analysis_query_concurrency_test_TESTS} PROPERTIES LABELS "unit;concurrency")
endif()
