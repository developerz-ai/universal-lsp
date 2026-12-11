if(DEFINED engine_update_flow_test_TESTS)
  set_tests_properties(${engine_update_flow_test_TESTS} PROPERTIES LABELS "unit;concurrency")
endif()
