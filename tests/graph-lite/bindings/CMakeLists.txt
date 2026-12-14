# Language-binding tests. Each suite loads the built shared library through its
# runtime's own FFI (bindings/<language>/), so they exist only for a SHARED
# graph-lite. `abi` is the coverage guard: every entry point graph-lite.h
# exports is bound by every binding.
#
# A suite is registered only when its toolchain is on PATH; run.sh itself fails
# on a missing one, which is what a CI job should call.
if(NOT GRAPH_LITE_LIBRARY_TYPE STREQUAL "SHARED")
    message(STATUS "graph-lite bindings: not tested (GRAPH_LITE_LIBRARY_TYPE is "
        "${GRAPH_LITE_LIBRARY_TYPE}; an FFI needs SHARED)")
    return()
endif()

set(_graph_lite_binding_tools
    "abi:bun" "python:python3" "ruby:ruby" "javascript:bun" "rust:cargo")
foreach(_pair IN LISTS _graph_lite_binding_tools)
    string(REPLACE ":" ";" _pair "${_pair}")
    list(GET _pair 0 _suite)
    list(GET _pair 1 _tool)
    find_program(GRAPH_LITE_BINDINGS_${_tool} ${_tool})
    if(NOT GRAPH_LITE_BINDINGS_${_tool})
        message(STATUS "graph-lite bindings: ${_suite} not registered (${_tool} not found)")
        continue()
    endif()
    add_test(NAME graph_lite_bindings_${_suite}
        COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/run.sh ${_suite})
    set_tests_properties(graph_lite_bindings_${_suite} PROPERTIES
        ENVIRONMENT "GRAPH_LITE_LIBRARY=$<TARGET_FILE:graph-lite>"
        LABELS "integration"
        TIMEOUT 600)
endforeach()
