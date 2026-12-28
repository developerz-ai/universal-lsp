#include "engine/core/arena.hpp"
#include "engine/core/mapped_file.hpp"
#include "temp_dir.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <memory_resource>
#include <new>
#include <stop_token>
#include <string>
#include <system_error>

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

TEST(EngineMappedFile, SourceIsNeverMapped) {
    const TempDir dir;
    for (const auto size : {std::size_t{0}, std::size_t{32}, MappedFile::mmap_threshold * 2}) {
        const auto bytes = pattern(size);
        const auto path = dir.write("source.ts", bytes);
        auto source = MappedFile::read_source(path);
        ASSERT_TRUE(source.has_value());
        EXPECT_FALSE(source.value().is_mapped());
        EXPECT_EQ(source.value().view(), bytes);
    }
}

class DuringAllocation final : public std::pmr::memory_resource {
public:
    std::function<void()> rewrite;

private:
    void* do_allocate(std::size_t n, std::size_t alignment) override {
        rewrite();
        return std::pmr::new_delete_resource()->allocate(n, alignment);
    }

    void do_deallocate(void* at, std::size_t n, std::size_t alignment) override {
        std::pmr::new_delete_resource()->deallocate(at, n, alignment);
    }

    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override {
        return this == &other;
    }
};

TEST(EngineMappedFile, WriterCanTruncateWhileSourceHandleIsOpen) {
    const TempDir dir;
    const auto path = dir.write("source.ts", pattern(MappedFile::mmap_threshold * 2));
    DuringAllocation interleave;
    unsigned reads = 0;
    interleave.rewrite = [&] {
        if (++reads == 1U) {
            std::ofstream writer(path, std::ios::binary | std::ios::trunc);
            writer << "complete";
            writer.close();
            EXPECT_TRUE(writer.good());
        }
    };
    const auto source = MappedFile::read_source(path, {.memory = &interleave});
    ASSERT_TRUE(source.has_value());
    EXPECT_EQ(reads, 2U);
    EXPECT_EQ(source.value().view(), "complete");
}

TEST(EngineMappedFile, EmptyRetryAfterShortReadDoesNotFinishTheSave) {
    const TempDir dir;
    const auto path = dir.write("source.ts", pattern(MappedFile::mmap_threshold * 2));
    std::ofstream writer;
    DuringAllocation interleave;
    interleave.rewrite = [&] {
        writer.open(path, std::ios::binary | std::ios::trunc);
        ASSERT_TRUE(writer.is_open());
    };

    const auto paused = MappedFile::read_source(path, {.memory = &interleave});
    ASSERT_TRUE(writer.is_open());
    ASSERT_FALSE(paused.has_value());
    EXPECT_EQ(paused.error().code(), ErrorCode::source_changed);

    writer << "complete";
    writer.close();
    ASSERT_TRUE(writer.good());
    const auto complete = MappedFile::read_source(path);
    ASSERT_TRUE(complete.has_value());
    EXPECT_EQ(complete.value().view(), "complete");
}

TEST(EngineMappedFile, RepeatedShortReadsAreRefused) {
    const TempDir dir;
    const auto path = dir.write("source.ts", pattern(4096));
    DuringAllocation interleave;
    unsigned writes = 0;
    interleave.rewrite = [&] {
        std::ofstream writer(path, std::ios::binary | std::ios::trunc);
        writer << pattern(4096U >> ++writes);
        writer.close();
        EXPECT_TRUE(writer.good());
    };
    const auto source = MappedFile::read_source(path, {.memory = &interleave});
    ASSERT_FALSE(source.has_value());
    EXPECT_EQ(source.error().code(), ErrorCode::source_changed);
    EXPECT_EQ(writes, 2U);
}

TEST(EngineMappedFile, FailedReopenDoesNotEraseAnObservedWrite) {
    const TempDir dir;
    const auto path = dir.write("source.ts", pattern(4096));
    DuringAllocation interleave;
    interleave.rewrite = [&] {
        std::ofstream writer(path, std::ios::binary | std::ios::trunc);
        writer.close();
        ASSERT_TRUE(writer.good());
        std::error_code error;
        std::filesystem::rename(path, dir.path() / "moved.ts", error);
        ASSERT_FALSE(error) << error.message();
    };
    const auto source = MappedFile::read_source(path, {.memory = &interleave});
    ASSERT_FALSE(source.has_value());
    EXPECT_EQ(source.error().code(), ErrorCode::source_changed);
}

TEST(EngineMappedFile, SourceLimitAppliesBeforeAllocation) {
    const TempDir dir;
    const auto path = dir.write("source.ts", "too large");
    DuringAllocation interleave;
    interleave.rewrite = [] { ADD_FAILURE() << "oversized source allocated a buffer"; };
    const auto source = MappedFile::read_source(path, {.max_bytes = 3, .memory = &interleave});
    ASSERT_FALSE(source.has_value());
    EXPECT_EQ(source.error().code(), ErrorCode::io);
}

TEST(EngineMappedFile, CancellationAfterAllocationRefusesTheBytes) {
    const TempDir dir;
    const auto path = dir.write("source.ts", "before");
    std::stop_source stop;
    DuringAllocation interleave;
    interleave.rewrite = [&] { stop.request_stop(); };
    const auto source =
        MappedFile::read_source(path, {.stop = stop.get_token(), .memory = &interleave});
    ASSERT_FALSE(source.has_value());
    EXPECT_EQ(source.error().code(), ErrorCode::cancelled);
}

TEST(EngineMappedFile, SameSizeWriteRequiresAnotherObservation) {
    const TempDir dir;
    const auto path = dir.write("source.ts", "before");
    DuringAllocation interleave;
    unsigned reads = 0;
    interleave.rewrite = [&] {
        if (++reads == 1U) {
            dir.write("source.ts", "after!");
            std::filesystem::last_write_time(path, std::filesystem::last_write_time(path) -
                                                       std::chrono::seconds{10});
        }
    };
    const auto source = MappedFile::read_source(path, {.memory = &interleave});
    ASSERT_TRUE(source.has_value());
    EXPECT_EQ(reads, 2U);
    EXPECT_EQ(source.value().view(), "after!");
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
