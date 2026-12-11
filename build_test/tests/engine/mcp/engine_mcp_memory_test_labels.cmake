if(DEFINED engine_mcp_memory_test_TESTS)
  set_tests_properties(${engine_mcp_memory_test_TESTS} PROPERTIES LABELS "unit;concurrency")
endif()
