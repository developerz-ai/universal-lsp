# engine — the LSP daemon core: transport, sessions, workspaces, worker pools,
# scheduler, file-watch/debounce pipeline, Lua embedding, MCP front-end.
#
# Depends on graph-lite. graph-lite never depends back.
add_library(ulsp_engine
    src/core/arena.cpp
    src/core/cancel.cpp
    src/core/error.cpp
    src/core/hash.cpp
    src/core/handles.cpp
    src/core/log.cpp
    src/core/mapped_file.cpp
    src/core/metrics.cpp
    src/core/strand.cpp
    src/core/thread_pool.cpp
    src/text/line_index.cpp
    src/text/position.cpp
    src/version.cpp
    src/watch/debounce.cpp
    src/workspace/config.cpp
    src/workspace/defaults.cpp
    src/workspace/file_table.cpp
    src/workspace/gitignore.cpp
    src/workspace/settle.cpp
    src/workspace/toml_lite.cpp
    src/workspace/walker.cpp
    src/workspace/workspace.cpp
    src/workspace/worktree.cpp)
add_library(ulsp::engine ALIAS ulsp_engine)

# One watcher backend and one directory lister per platform (engine/include/engine/watch/watcher.hpp).
if(WIN32)
    target_sources(ulsp_engine PRIVATE src/watch/rdcw.cpp src/workspace/dir_reader_win.cpp)
elseif(APPLE)
    target_sources(ulsp_engine PRIVATE src/watch/fsevents.cpp src/workspace/dir_reader_posix.cpp)
    target_link_libraries(ulsp_engine PRIVATE "-framework CoreServices")
else()
    target_sources(ulsp_engine PRIVATE src/watch/inotify.cpp src/workspace/dir_reader_posix.cpp)
endif()

target_include_directories(ulsp_engine
    PUBLIC  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)

find_package(Threads REQUIRED)

target_link_libraries(ulsp_engine
    PUBLIC  graph-lite::graph-lite Threads::Threads
    PRIVATE ulsp_warnings ulsp_sanitizers vendor::xxhash)
