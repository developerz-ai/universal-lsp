if(DEFINED engine_workspace_index_test_TESTS)
  set_tests_properties(${engine_workspace_index_test_TESTS} PROPERTIES LABELS "unit;concurrency")
endif()
