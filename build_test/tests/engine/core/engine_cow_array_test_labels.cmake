if(DEFINED engine_cow_array_test_TESTS)
  set_tests_properties(${engine_cow_array_test_TESTS} PROPERTIES LABELS "unit;concurrency")
endif()
