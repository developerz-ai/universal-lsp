if(DEFINED engine_walker_test_TESTS)
  set_tests_properties(${engine_walker_test_TESTS} PROPERTIES LABELS "unit;concurrency")
endif()
