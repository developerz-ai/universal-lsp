# MCP end to end through the built binary (plan 101 slice 13): a scratch copy
# of the polyglot fixture, `ulsp init` into a scratch cache, then `ulsp serve
# --mcp --no-daemon` in the repo (dz contract #1: project = cwd) with scripted
# requests; every answer checked, and the process ends by itself on EOF.
#
#   cmake -DULSP=<path> -DFIXTURE=<dir> -DWORK_DIR=<dir> -P stdio_e2e.cmake
cmake_minimum_required(VERSION 3.24)

foreach(var ULSP FIXTURE WORK_DIR)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "stdio_e2e.cmake needs -D${var}=...")
    endif()
endforeach()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")
file(COPY "${FIXTURE}/" DESTINATION "${WORK_DIR}/repo")
# A repository of its own: the build directory lies inside ours, which would be the one asked.
file(WRITE "${WORK_DIR}/repo/.git/HEAD" "ref: refs/heads/main\n")
set(env_cmd "${CMAKE_COMMAND}" -E env "XDG_CACHE_HOME=${WORK_DIR}/xdg" "HOME=${WORK_DIR}/home")

execute_process(
    COMMAND ${env_cmd} "${ULSP}" init --no-marker
    WORKING_DIRECTORY "${WORK_DIR}/repo"
    OUTPUT_VARIABLE out ERROR_VARIABLE err RESULT_VARIABLE rc TIMEOUT 60)
if(NOT rc STREQUAL "0")
    message(FATAL_ERROR "ulsp init exited ${rc}\n${out}\n${err}")
endif()

set(input "${WORK_DIR}/stdin.txt")
file(WRITE "${input}" "")
foreach(line
    [=[{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"e2e","version":"1"}}}]=]
    [=[{"jsonrpc":"2.0","method":"notifications/initialized"}]=]
    [=[{"jsonrpc":"2.0","id":2,"method":"tools/list"}]=]
    [=[{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"explore","arguments":{"query":"open_store"}}}]=]
    [=[{"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"impact","arguments":{"diff":"--- a/pkg/store.py\n+++ b/pkg/store.py\n@@ -7,1 +7,1 @@\n-    return Store()\n+    return Store(1)\n","depth":5}}}]=]
    [=[{"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"explore","arguments":{"query":7}}}]=]
    [=[{"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"nope","arguments":{}}}]=])
    file(APPEND "${input}" "${line}\n")
endforeach()

execute_process(
    COMMAND ${env_cmd} "${ULSP}" serve --mcp --no-daemon
    WORKING_DIRECTORY "${WORK_DIR}/repo"
    INPUT_FILE "${input}"
    OUTPUT_VARIABLE out ERROR_VARIABLE err RESULT_VARIABLE rc TIMEOUT 60)
if(NOT rc STREQUAL "0")
    message(FATAL_ERROR "ulsp serve --mcp exited '${rc}'\n--- stdout\n${out}\n--- stderr\n${err}")
endif()

function(expect pattern)
    string(FIND "${out}" "${pattern}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "ulsp output lacks ${pattern}\n--- stdout\n${out}\n--- stderr\n${err}")
    endif()
endfunction()

expect([=["serverInfo":{"name":"ulsp"]=])
expect([=["name":"structural_search"]=])
expect([=["_meta":{"anthropic/alwaysLoad":true}]=])
expect([=[- `open_store` (pkg/store.py:6) — 1 caller in `pkg/service.py`; tests: `tests/test_service.py`]=])
expect([=[6\tdef open_store():]=])
expect([=[2 certain; depth ≤ 5]=])
expect([=["id":5,"result":{"content":[{"type":"text","text":"status: error]=])
expect([=["id":5,"result":{"content":[{"type":"text","text":"status: error\nsummary: 'query' must be a string]=])
expect([=["id":6,"error":{"code":-32602]=])
string(REGEX MATCHALL "\n" lines "${out}")
list(LENGTH lines count)
if(NOT count EQUAL 6)
    message(FATAL_ERROR "expected 6 response lines, got ${count}\n${out}")
endif()
