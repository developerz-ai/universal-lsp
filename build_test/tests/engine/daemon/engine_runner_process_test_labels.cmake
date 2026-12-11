if(DEFINED engine_runner_process_test_TESTS)
  set_tests_properties(${engine_runner_process_test_TESTS} PROPERTIES LABELS "unit;integration;concurrency")
endif()
