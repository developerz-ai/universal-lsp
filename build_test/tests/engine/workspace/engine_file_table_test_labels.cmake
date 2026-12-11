if(DEFINED engine_file_table_test_TESTS)
  set_tests_properties(${engine_file_table_test_TESTS} PROPERTIES LABELS "unit;concurrency")
endif()
