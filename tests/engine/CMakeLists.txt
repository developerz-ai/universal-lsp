ulsp_add_test(engine_version_test
    SOURCES version_test.cpp
    LINK    ulsp::engine)

add_subdirectory(cli)
add_subdirectory(contract)
add_subdirectory(core)
add_subdirectory(crash)
add_subdirectory(daemon)
add_subdirectory(dz_contract)
add_subdirectory(edit)
add_subdirectory(index)
add_subdirectory(install)
add_subdirectory(lsp)
add_subdirectory(mcp)
add_subdirectory(perf)
add_subdirectory(plugin)
add_subdirectory(rpc)
add_subdirectory(text)
add_subdirectory(transport)
add_subdirectory(update)
add_subdirectory(workspace)

if(ULSP_BUILD_FUZZ)
    add_subdirectory(fuzz)
endif()

# Third-party runtime dependencies (cmake/ThirdParty.cmake) build under our flags and
# sanitizers and each does one real thing.
ulsp_add_test(engine_deps_smoke_test
    SOURCES deps_smoke_test.cpp
    LINK    vendor::yyjson vendor::unordered_dense vendor::xxhash vendor::lua vendor::asio
            vendor::mimalloc)
