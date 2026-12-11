if(DEFINED engine_dz_contract_test_TESTS)
  set_tests_properties(${engine_dz_contract_test_TESTS} PROPERTIES LABELS "unit;concurrency")
endif()
