if(DEFINED engine_lsp_navigation_test_TESTS)
  set_tests_properties(${engine_lsp_navigation_test_TESTS} PROPERTIES LABELS "unit;concurrency")
endif()
