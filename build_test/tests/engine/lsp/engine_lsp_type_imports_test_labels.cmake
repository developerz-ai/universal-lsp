if(DEFINED engine_lsp_type_imports_test_TESTS)
  set_tests_properties(${engine_lsp_type_imports_test_TESTS} PROPERTIES LABELS "unit;concurrency")
endif()
