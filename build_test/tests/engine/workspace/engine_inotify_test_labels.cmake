if(DEFINED engine_inotify_test_TESTS)
  set_tests_properties(${engine_inotify_test_TESTS} PROPERTIES LABELS "unit;integration;concurrency")
endif()
