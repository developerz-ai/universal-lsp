if(DEFINED engine_gitignore_golden_test_TESTS)
  set_tests_properties(${engine_gitignore_golden_test_TESTS} PROPERTIES LABELS "unit;concurrency")
endif()
