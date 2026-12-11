if(DEFINED engine_cache_test_TESTS)
  set_tests_properties(${engine_cache_test_TESTS} PROPERTIES LABELS "unit;concurrency")
endif()
