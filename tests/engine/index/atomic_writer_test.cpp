// Replacing a cache file: whole or not at all, also while somebody reads the old one.
#include "../core/temp_dir.hpp"
#include "engine/cache/ulix.hpp"

#include <gtest/gtest.h>

#include <fstream>
#include <sstream>
#include <stdexcept>

#if defined(_WIN32)
#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace ulsp::test {
namespace {

namespace fs = std::filesystem;

std::string read_all(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

TEST(EngineUlix, WriteAtomicLeavesTheOldFileOnACrash) {
    const TempDir dir;
    const fs::path p = dir.path() / "f";
    cache::write_atomic(p, "old");
    for (const std::string step : {"write", "write-half", "fsync", "rename"}) {
        EXPECT_THROW(cache::write_atomic(p, "new bytes",
                                         [&](std::string_view at) {
                                             if (at == step) {
                                                 throw std::runtime_error(step);
                                             }
                                         }),
                     std::runtime_error);
        EXPECT_EQ(read_all(p), "old") << step;
    }
    cache::write_atomic(p, "new");
    EXPECT_EQ(read_all(p), "new");
}

#if defined(_WIN32)
// Whoever reads the old index forbids its replacement while it has the file open.
TEST(EngineUlix, WriteAtomicWaitsForAReaderOfTheOldFile) {
    const TempDir dir;
    const auto path = dir.path() / "index.ulix";
    cache::write_atomic(path, "old");
    const auto open = [&] {
        return core::own_handle(::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
    };
    auto reader = open();
    ASSERT_NE(reader, nullptr);
    int blocked = 0;
    cache::write_atomic(path, "new", [&](std::string_view step) {
        if (step == "rename blocked" && ++blocked == 2) {
            reader.reset();
        }
    });
    EXPECT_EQ(blocked, 2);
    EXPECT_EQ(read_all(path), "new");

    reader = open();
    EXPECT_THROW(cache::write_atomic(path, "newer"), core::IoError);
    reader.reset();
    EXPECT_EQ(read_all(path), "new");
}
#endif

} // namespace
} // namespace ulsp::test
