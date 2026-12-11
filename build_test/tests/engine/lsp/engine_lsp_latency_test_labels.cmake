if(DEFINED engine_lsp_latency_test_TESTS)
  set_tests_properties(${engine_lsp_latency_test_TESTS} PROPERTIES LABELS "unit;integration")
endif()
