# dz contract items 4-8 (plan 101 slice 26): what developerz.ai relies on.
ulsp_add_test(engine_dz_contract_test
    SOURCES dz_contract_test.cpp
    LINK    ulsp::index
    LABELS  concurrency)
target_compile_definitions(engine_dz_contract_test PRIVATE
    ULSP_POLYGLOT_FIXTURE="${CMAKE_CURRENT_SOURCE_DIR}/../fixtures/polyglot"
    ULSP_CLI_GOLDEN="${CMAKE_CURRENT_SOURCE_DIR}/../cli/golden")
