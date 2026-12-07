ulsp_add_test(engine_version_test
    SOURCES version_test.cpp
    LINK    ulsp::engine)

# Third-party runtime dependencies (cmake/ThirdParty.cmake) build under our flags and
# sanitizers and each does one real thing.
ulsp_add_test(engine_deps_smoke_test
    SOURCES deps_smoke_test.cpp
    LINK    vendor::yyjson vendor::unordered_dense vendor::xxhash vendor::lua vendor::asio
            vendor::mimalloc)
