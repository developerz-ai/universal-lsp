#include "engine/core/arena.hpp"
#include "engine/core/mapped_file.hpp"
#include "temp_dir.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <filesystem>
#include <limits>
#include <memory_resource>
#include <new>
#include <string>

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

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

/// Counts what it hands out; refuses once `limit` allocations have been made.
class CountingResource : public std::pmr::memory_resource {
public:
    explicit CountingResource(std::size_t limit = std::numeric_limits<std::size_t>::max())
        : limit_(limit) {}

    std::size_t allocations() const { return allocations_; }

private:
    void* do_allocate(std::size_t bytes, std::size_t align) override {
        if (allocations_ == limit_) {
            throw std::bad_alloc();
        }
        ++allocations_;
        return std::pmr::new_delete_resource()->allocate(bytes, align);
    }

    void do_deallocate(void* p, std::size_t bytes, std::size_t align) override {
        std::pmr::new_delete_resource()->deallocate(p, bytes, align);
    }

    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override {
        return this == &other;
    }

    std::size_t limit_;
    std::size_t allocations_ = 0;
};

TEST(EngineMappedFile, SmallFileBufferComesFromTheGivenResource) {
    const TempDir dir;
    CountingResource counting;
    auto file = MappedFile::open(dir.write("a.txt", pattern(300)), &counting);
    ASSERT_TRUE(file.has_value());
    EXPECT_EQ(file.value().view(), pattern(300));
    EXPECT_GE(counting.allocations(), 1U);
}

TEST(EngineMappedFile, SmallFileBufferFromAnArenaReads) {
    const TempDir dir;
    ulsp::core::JobArena arena;
    const ulsp::core::ArenaScope scope(arena);
    auto file = MappedFile::open(dir.write("a.txt", pattern(300)), scope.resource());
    ASSERT_TRUE(file.has_value());
    EXPECT_EQ(file.value().view(), pattern(300));
}

TEST(EngineMappedFile, MoveAssignAcrossResourcesNeverAllocates) {
    const TempDir dir;
    CountingResource exhausted(1); // enough for its own buffer, nothing more
    MappedFile target = MappedFile::open(dir.write("t.txt", pattern(300)), &exhausted).value();
    MappedFile source = MappedFile::open(dir.write("s.txt", pattern(500))).value();
    target = std::move(source); // noexcept: allocating from `exhausted` would terminate
    EXPECT_EQ(target.view(), pattern(500));
    EXPECT_EQ(exhausted.allocations(), 1U);
}

// An editor or a formatter that saves in place cuts the file to nothing and writes it again. A page
// of a mapping that is past the end by then is a SIGBUS, and one process serves every session.
TEST(EngineMappedFile, AFileOfTheRepositoryMayBeCutShortWhileItIsRead) {
    const TempDir dir;
    const auto contents = pattern(MappedFile::mmap_threshold * 4 + 3);
    const auto path = dir.write("large.ts", contents);
    const auto file = MappedFile::open_beneath(dir.path(), "large.ts");
    ASSERT_TRUE(file.has_value()) << file.error().what();
    ASSERT_FALSE(file.value().is_mapped());
    std::filesystem::resize_file(path, 0);
    EXPECT_EQ(file.value().view(), contents);
}

TEST(EngineMappedFile, ALargeFileOfTheRepositoryTakesNothingOfTheSmallBuffer) {
    const TempDir dir;
    const auto contents = pattern(MappedFile::mmap_threshold);
    dir.write("large.ts", contents);
    CountingResource arena(1);
    const auto file = MappedFile::open_beneath(dir.path(), "large.ts", &arena);
    ASSERT_TRUE(file.has_value()) << file.error().what();
    EXPECT_EQ(file.value().view(), contents);
    EXPECT_EQ(arena.allocations(), 0U);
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

#if !defined(_WIN32)
TEST(EngineMappedFile, FifoWithNoWriterIsAnIoErrorNotAHang) {
    const TempDir dir;
    const auto fifo = dir.path() / "pipe";
    ASSERT_EQ(::mkfifo(fifo.c_str(), 0600), 0);
    const auto file = MappedFile::open(fifo); // a blocking open() never returns here
    ASSERT_FALSE(file.has_value());
    EXPECT_EQ(file.error().code(), ErrorCode::io);
}
#endif

} // namespace
