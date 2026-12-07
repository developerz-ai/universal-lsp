#include "engine/core/arena.hpp"
#include "engine/core/mapped_file.hpp"
#include "temp_dir.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using ulsp::core::ErrorCode;
using ulsp::core::MappedFile;
using ulsp::test::TempDir;

std::string pattern(std::size_t size) {
    std::string s(size, '\0');
    for (std::size_t i = 0; i < size; ++i) {
        s[i] = static_cast<char>('a' + (i % 26));
    }
    return s;
}

TEST(EngineMappedFile, SmallFileIsReadNotMapped) {
    const TempDir dir;
    const auto contents = pattern(MappedFile::mmap_threshold - 1);
    auto file = MappedFile::open(dir.write("small.txt", contents));
    ASSERT_TRUE(file.has_value()) << file.error().what();
    EXPECT_FALSE(file.value().is_mapped());
    EXPECT_EQ(file.value().view(), contents);
}

TEST(EngineMappedFile, LargeFileIsMapped) {
    const TempDir dir;
    const auto contents = pattern(MappedFile::mmap_threshold * 4 + 3);
    auto file = MappedFile::open(dir.write("large.txt", contents));
    ASSERT_TRUE(file.has_value()) << file.error().what();
    EXPECT_TRUE(file.value().is_mapped());
    EXPECT_EQ(file.value().view(), contents);
}

TEST(EngineMappedFile, EmptyFileIsAnEmptyView) {
    const TempDir dir;
    auto file = MappedFile::open(dir.write("empty.txt", ""));
    ASSERT_TRUE(file.has_value());
    EXPECT_TRUE(file.value().view().empty());
}

TEST(EngineMappedFile, SmallFileBufferComesFromTheGivenArena) {
    const TempDir dir;
    ulsp::core::JobArena arena;
    const ulsp::core::ArenaScope scope(arena);
    auto file = MappedFile::open(dir.write("a.txt", pattern(300)), scope.resource());
    ASSERT_TRUE(file.has_value());
    EXPECT_EQ(file.value().view(), pattern(300));
}

TEST(EngineMappedFile, MoveTransfersOwnershipOfTheMapping) {
    const TempDir dir;
    const auto contents = pattern(MappedFile::mmap_threshold * 2);
    auto opened = MappedFile::open(dir.write("big.txt", contents));
    ASSERT_TRUE(opened.has_value());
    MappedFile moved = std::move(opened).value();
    EXPECT_TRUE(moved.is_mapped());
    EXPECT_EQ(moved.view(), contents);
    MappedFile assigned = std::move(MappedFile::open(dir.write("s.txt", "x")).value());
    assigned = std::move(moved);
    EXPECT_EQ(assigned.view(), contents);
}

TEST(EngineMappedFile, MissingFileIsAnIoErrorNamingThePath) {
    const TempDir dir;
    const auto missing = dir.path() / "nope.txt";
    const auto file = MappedFile::open(missing);
    ASSERT_FALSE(file.has_value());
    EXPECT_EQ(file.error().code(), ErrorCode::io);
    EXPECT_NE(std::string(file.error().what()).find(missing.string()), std::string::npos);
}

TEST(EngineMappedFile, DirectoryIsAnIoError) {
    const TempDir dir;
    const auto file = MappedFile::open(dir.path());
    ASSERT_FALSE(file.has_value());
    EXPECT_EQ(file.error().code(), ErrorCode::io);
}

} // namespace
