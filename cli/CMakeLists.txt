# cli — the `ulsp` binary. Wiring only: main.cpp forwards argv to
# ulsp::daemon::run_main (engine/include/engine/daemon/entry.hpp): the batch verbs
# (init, sync, status, search, impact, ...), `--version` and `serve`.
add_executable(ulsp main.cpp)
if(WIN32)
    target_sources(ulsp PRIVATE "${PROJECT_SOURCE_DIR}/cmake/Utf8.manifest")
endif()
target_link_libraries(ulsp PRIVATE ulsp::daemon ulsp::update ulsp::install ulsp_warnings ulsp_sanitizers)
# `bin/dev run ulsp` and the CLI smoke test find it at the build root.
set_target_properties(ulsp PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}")

# mimalloc replaces malloc/free and operator new/delete in this binary only, by
# static override: its single TU built with MI_MALLOC_OVERRIDE, linked as
# objects so the definitions win over libc's. Not under a sanitizer: ASan and
# TSan must own the allocator to see the bugs they exist for (cmake/deps/mimalloc.cmake).
if(ULSP_SANITIZE STREQUAL "OFF")
    add_library(ulsp_mimalloc_override OBJECT "${mimalloc_SOURCE_DIR}/src/static.c")
    target_include_directories(ulsp_mimalloc_override SYSTEM PRIVATE
        "${mimalloc_SOURCE_DIR}/include")
    target_compile_definitions(ulsp_mimalloc_override PRIVATE
        MI_MALLOC_OVERRIDE MI_STATIC_LIB
        # No transparent huge pages: a freed 64 KiB page goes back to the kernel only if
        # it is not part of one, and the daemon holds many thin per-thread heaps
        # (docs/engine/daemon.md, "Memory goes back").
        MI_DEFAULT_ALLOW_THP=0)
    ulsp_third_party_target(ulsp_mimalloc_override)
    if(NOT MSVC)
        # In every build, for the soak reads by its types what is in use of the heap
        # (scripts/qa/lib/live-heap.gdb.py). One file; what ships has it in the debug archive.
        target_compile_options(ulsp_mimalloc_override PRIVATE -g)
    endif()
    target_link_libraries(ulsp PRIVATE ulsp_mimalloc_override Threads::Threads)
    target_sources(ulsp PRIVATE allocator.cpp)
    target_include_directories(ulsp SYSTEM PRIVATE "${mimalloc_SOURCE_DIR}/include")
    target_compile_definitions(ulsp PRIVATE ULSP_MIMALLOC)
endif()
