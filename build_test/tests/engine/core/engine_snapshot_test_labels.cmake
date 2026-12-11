if(DEFINED engine_snapshot_test_TESTS)
  set_tests_properties(${engine_snapshot_test_TESTS} PROPERTIES LABELS "unit;concurrency")
endif()
