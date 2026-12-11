if(DEFINED engine_lsp_incremental_test_TESTS)
  set_tests_properties(${engine_lsp_incremental_test_TESTS} PROPERTIES LABELS "unit;concurrency")
endif()
