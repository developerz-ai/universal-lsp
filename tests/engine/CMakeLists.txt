ulsp_add_test(engine_version_test
    SOURCES version_test.cpp
    LINK    ulsp::engine)

add_subdirectory(core)
add_subdirectory(text)
add_subdirectory(plugin)
add_subdirectory(workspace)

# Vendored runtime dependencies (cmake/Vendored.cmake) build under our flags and
# sanitizers and each does one real thing.
ulsp_add_test(engine_deps_smoke_test
    SOURCES deps_smoke_test.cpp
    LINK    vendor::yyjson vendor::unordered_dense vendor::xxhash vendor::lua vendor::asio
            vendor::mimalloc)
