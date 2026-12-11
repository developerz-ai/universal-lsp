if(DEFINED engine_dispatcher_test_TESTS)
  set_tests_properties(${engine_dispatcher_test_TESTS} PROPERTIES LABELS "unit;concurrency")
endif()
