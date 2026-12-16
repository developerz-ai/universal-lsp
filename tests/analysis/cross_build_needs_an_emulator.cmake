# cmake/CrossBuild.cmake refuses a cross build with no emulator, and nothing else.
function(configure_as out_exit out_said)
    execute_process(COMMAND ${CMAKE_COMMAND} ${ARGN} -P ${GUARD}
        RESULT_VARIABLE _exit
        ERROR_VARIABLE _said)
    set(${out_exit} "${_exit}" PARENT_SCOPE)
    set(${out_said} "${_said}" PARENT_SCOPE)
endfunction()

configure_as(_exit _said -DCMAKE_CROSSCOMPILING=TRUE)
if(_exit EQUAL 0)
    message(FATAL_ERROR "a cross build without an emulator was let through")
endif()
if(NOT _said MATCHES "ulsp_language_table" OR
   NOT _said MATCHES "Fix:[ \n]+set[ \n]+CMAKE_CROSSCOMPILING_EMULATOR")
    message(FATAL_ERROR "the guard does not name the problem and the fix: ${_said}")
endif()

foreach(_allowed "-DCMAKE_CROSSCOMPILING=FALSE"
                 "-DCMAKE_CROSSCOMPILING=TRUE;-DCMAKE_CROSSCOMPILING_EMULATOR=qemu-aarch64")
    configure_as(_exit _said ${_allowed})
    if(NOT _exit EQUAL 0)
        message(FATAL_ERROR "${_allowed} was refused: ${_said}")
    endif()
endforeach()
