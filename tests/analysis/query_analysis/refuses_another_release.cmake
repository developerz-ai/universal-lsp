# The patch script has to stop on a query.c it was not written for, and to say what to do.
execute_process(
    COMMAND ${CMAKE_COMMAND} -DTREE_SITTER_SRC=${CMAKE_CURRENT_LIST_DIR}/other_release
            -DTREE_SITTER_PATCHED=${OUT} -P ${PATCH}
    RESULT_VARIABLE _exit
    ERROR_VARIABLE _said)
if(_exit EQUAL 0)
    message(FATAL_ERROR "the script took another release's query.c")
endif()
if(NOT _said MATCHES "Fix:[ \n]+read what changed")
    message(FATAL_ERROR "the script does not say what to do: ${_said}")
endif()
