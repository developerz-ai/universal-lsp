# daemon — thin entrypoint. Wiring only; logic belongs in engine/.
#
#   universal-lsp   the persistent per-user daemon (ADR 0013). The shim — `ulsp
#                   serve --lsp|--mcp` — starts the same code as `ulsp daemon
#                   run`, so a daemon is always the version of the shim that
#                   spawned it; this target is the same entry under the
#                   product's name, for service managers that start it directly.
add_executable(universal-lsp main.cpp)
if(WIN32)
    target_sources(universal-lsp PRIVATE "${PROJECT_SOURCE_DIR}/cmake/Utf8.manifest")
endif()
target_link_libraries(universal-lsp PRIVATE ulsp::daemon ulsp_warnings ulsp_sanitizers)
set_target_properties(universal-lsp PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")
