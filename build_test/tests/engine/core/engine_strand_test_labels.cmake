if(DEFINED engine_strand_test_TESTS)
  set_tests_properties(${engine_strand_test_TESTS} PROPERTIES LABELS "unit;concurrency")
endif()
