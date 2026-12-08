# CLI smoke: runs the built `ulsp serve --<PROTOCOL> --no-daemon` with a
# scripted stdin, then checks the answers and that the process ended by itself
# (stdin EOF for MCP, `exit` for LSP) with exit code 0. The harness launches
# our own binary; the binary launches nothing.
#
#   cmake -DULSP=<path> -DPROTOCOL=mcp|lsp -DWORK_DIR=<dir> -P serve_smoke.cmake
cmake_minimum_required(VERSION 3.24)

foreach(var ULSP PROTOCOL WORK_DIR)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "serve_smoke.cmake needs -D${var}=...")
    endif()
endforeach()

file(MAKE_DIRECTORY "${WORK_DIR}")
set(input "${WORK_DIR}/${PROTOCOL}-stdin.txt")
file(WRITE "${input}" "")

function(add_message text)
    if(PROTOCOL STREQUAL "lsp")
        string(LENGTH "${text}" bytes)
        file(APPEND "${input}" "Content-Length: ${bytes}\r\n\r\n${text}")
    else()
        file(APPEND "${input}" "${text}\n")
    endif()
endfunction()

function(expect_output pattern)
    string(FIND "${out}" "${pattern}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "ulsp output lacks ${pattern}\n--- stdout\n${out}\n--- stderr\n${err}")
    endif()
endfunction()

if(PROTOCOL STREQUAL "mcp")
    add_message([=[{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"smoke","version":"1"}}}]=])
    add_message([=[{"jsonrpc":"2.0","method":"notifications/initialized"}]=])
    add_message([=[{"jsonrpc":"2.0","id":2,"method":"tools/list"}]=])
    add_message([=[{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"status","arguments":{}}}]=])
elseif(PROTOCOL STREQUAL "lsp")
    add_message([=[{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"capabilities":{"general":{"positionEncodings":["utf-16","utf-8"]}}}}]=])
    add_message([=[{"jsonrpc":"2.0","method":"initialized","params":{}}]=])
    add_message([=[{"jsonrpc":"2.0","id":2,"method":"shutdown"}]=])
    add_message([=[{"jsonrpc":"2.0","method":"exit"}]=])
else()
    message(FATAL_ERROR "PROTOCOL must be mcp or lsp, got '${PROTOCOL}'")
endif()

# A scratch cache: the MCP server keeps its indexes (and logs) under the
# cache home, never the user's.
file(MAKE_DIRECTORY "${WORK_DIR}/${PROTOCOL}-cwd")
execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "XDG_CACHE_HOME=${WORK_DIR}/xdg"
            "${ULSP}" serve --${PROTOCOL} --no-daemon
    WORKING_DIRECTORY "${WORK_DIR}/${PROTOCOL}-cwd"
    INPUT_FILE "${input}"
    OUTPUT_VARIABLE out
    ERROR_VARIABLE err
    RESULT_VARIABLE rc
    TIMEOUT 30)

if(NOT rc STREQUAL "0")
    message(FATAL_ERROR "ulsp serve --${PROTOCOL} exited with '${rc}'\n--- stdout\n${out}\n--- stderr\n${err}")
endif()

if(PROTOCOL STREQUAL "mcp")
    expect_output([=[{"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"2025-06-18"]=])
    expect_output([=["serverInfo":{"name":"ulsp"]=])
    expect_output([=["id":2,"result":{"tools":[{"name":"explore"]=])
    expect_output([=[{"name":"status",]=])
    # Status names no workspace, so it loads none: the process alone (ADR 0015).
    expect_output([=["id":3,"result":{"content":[{"type":"text","text":"status: ok]=])
    expect_output([=[uptime_s: ]=])
    expect_output([=[workspaces: 0]=])
    string(REGEX MATCHALL "\n" lines "${out}")
    list(LENGTH lines count)
    if(NOT count EQUAL 3)
        message(FATAL_ERROR "expected 3 response lines, got ${count}\n${out}")
    endif()
else()
    expect_output([=["positionEncoding":"utf-8"]=])
    expect_output([=[{"jsonrpc":"2.0","id":2,"result":null}]=])
endif()
