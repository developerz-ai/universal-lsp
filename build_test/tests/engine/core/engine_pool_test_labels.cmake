if(DEFINED engine_pool_test_TESTS)
  set_tests_properties(${engine_pool_test_TESTS} PROPERTIES LABELS "unit;concurrency")
endif()
