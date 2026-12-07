# cli — the `ulsp` binary. Wiring only: main.cpp forwards argv to
# ulsp::runner::run_cli (engine/include/engine/runner/runner.hpp).
#
#   ulsp --version                  bare X.Y.Z
#   ulsp serve --lsp|--mcp --no-daemon   runner mode over stdio (ADR 0013)
add_executable(ulsp main.cpp)
target_link_libraries(ulsp PRIVATE ulsp::engine ulsp::update ulsp::install ulsp_warnings ulsp_sanitizers)
# `bin/dev run ulsp` and the CLI smoke test find it at the build root.
set_target_properties(ulsp PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")

# mimalloc replaces malloc/free and operator new/delete in this binary only, by
# static override: its single TU built with MI_MALLOC_OVERRIDE, linked as
# objects so the definitions win over libc's. Not under a sanitizer: ASan and
# TSan must own the allocator to see the bugs they exist for (cmake/deps/mimalloc.cmake).
if(ULSP_SANITIZE STREQUAL "OFF")
    add_library(ulsp_mimalloc_override OBJECT "${ULSP_THIRD_PARTY}/mimalloc/src/static.c")
    target_include_directories(ulsp_mimalloc_override SYSTEM PRIVATE
        "${ULSP_THIRD_PARTY}/mimalloc/include")
    target_compile_definitions(ulsp_mimalloc_override PRIVATE MI_MALLOC_OVERRIDE MI_STATIC_LIB)
    ulsp_vendored_target(ulsp_mimalloc_override)
    target_link_libraries(ulsp PRIVATE ulsp_mimalloc_override Threads::Threads)
endif()
