set(case CSharpArity.ExactTypesSurviveCheckpointAndOldFormatRebuild)
execute_process(COMMAND ${TEST_EMULATOR} "${TEST_EXE}" "--gtest_filter=${case}"
    --gtest_brief=0 --gtest_color=no
    RESULT_VARIABLE status OUTPUT_VARIABLE output)
if(NOT status STREQUAL "0" OR NOT output MATCHES "\\[       OK \\] CSharpArity\\.ExactTypesSurviveCheckpointAndOldFormatRebuild")
    message(FATAL_ERROR "${case} did not pass (exit ${status}):\n${output}")
endif()
