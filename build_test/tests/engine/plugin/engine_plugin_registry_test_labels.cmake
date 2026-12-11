if(DEFINED engine_plugin_registry_test_TESTS)
  set_tests_properties(${engine_plugin_registry_test_TESTS} PROPERTIES LABELS "unit;concurrency")
endif()
