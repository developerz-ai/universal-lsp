# engine — the LSP daemon core: transport, sessions, workspaces, worker pools,
# scheduler, file-watch/debounce pipeline, Lua embedding, MCP front-end.
#
# Depends on graph-lite. graph-lite never depends back.
add_library(ulsp_engine
    src/core/arena.cpp
    src/core/cancel.cpp
    src/core/error.cpp
    src/core/handles.cpp
    src/core/log.cpp
    src/core/mapped_file.cpp
    src/core/metrics.cpp
    src/core/strand.cpp
    src/core/thread_pool.cpp
    src/text/line_index.cpp
    src/text/position.cpp
    src/version.cpp)
add_library(ulsp::engine ALIAS ulsp_engine)

target_include_directories(ulsp_engine PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)

find_package(Threads REQUIRED)

target_link_libraries(ulsp_engine
    PUBLIC  graph-lite::graph-lite Threads::Threads
    PRIVATE ulsp_warnings ulsp_sanitizers)
