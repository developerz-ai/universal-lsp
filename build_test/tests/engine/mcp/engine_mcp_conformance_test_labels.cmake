if(DEFINED engine_mcp_conformance_test_TESTS)
  set_tests_properties(${engine_mcp_conformance_test_TESTS} PROPERTIES LABELS "unit;concurrency")
endif()
