#include "core/meddle_with_read.hpp"
#include "engine/core/arena.hpp"
#include "engine/core/mapped_file.hpp"
#include "engine/core/path_encoding.hpp"
#include "temp_dir.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <filesystem>
#include <functional>
#include <limits>
#include <memory_resource>
#include <new>
#include <string>
#include <utility>

#if !defined(_WIN32)
#include <sys/stat.h>
#include <unistd.h>
#endif
#if defined(__linux__)
#include "ask_for_pages.hpp"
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

TEST(EngineMappedFile, PrefixIsBoundedAndConfined) {
    const TempDir dir;
    dir.write("source", "abcdef");
    const auto prefix = MappedFile::prefix_beneath(dir.path(), "source", 3);
    ASSERT_TRUE(prefix.has_value());
    EXPECT_EQ(prefix.value(), "abc");
    EXPECT_EQ(MappedFile::prefix_beneath(dir.path(), "source", 9).value(), "abcdef");
    EXPECT_EQ(MappedFile::prefix_beneath(dir.path(), "source", 0).value(), "");
    EXPECT_FALSE(MappedFile::prefix_beneath(dir.path(), "../source", 3).has_value());
    EXPECT_FALSE(MappedFile::prefix_beneath(dir.path(), ".", 3).has_value());
    const auto large = pattern(MappedFile::mmap_threshold * 2);
    dir.write("large", large);
    EXPECT_EQ(MappedFile::prefix_beneath(dir.path(), "large", 8192).value(), large.substr(0, 8192));
}

TEST(EngineMappedFile, PrefixDoesNotFollowLinks) {
    const TempDir dir;
    const TempDir outside;
    const auto target = outside.write("source", "outside");
    std::error_code error;
    std::filesystem::create_symlink(target, dir.path() / "link", error);
    if (error) {
        GTEST_SKIP() << error.message();
    }
    EXPECT_FALSE(MappedFile::prefix_beneath(dir.path(), "link", 3).has_value());
}

TEST(EngineMappedFile, ALargeFileIsMappedWhereThatIsAskedFor) {
    const TempDir dir;
    const auto contents = pattern(MappedFile::mmap_threshold * 4 + 3);
    EXPECT_FALSE(MappedFile::open(dir.write("large.txt", contents)).value().is_mapped());
    auto file = MappedFile::map(dir.path() / "large.txt");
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

/// Runs `act` with 1, 2, ... before each piece of a file that is read.
class Meddler {
public:
    explicit Meddler(std::function<void(int)> act) {
        act_ = std::move(act);
        calls_ = 0;
        ulsp::core::meddle_with_read = [] { act_(++calls_); };
    }

    ~Meddler() { ulsp::core::meddle_with_read = nullptr; }

    Meddler(const Meddler&) = delete;
    Meddler& operator=(const Meddler&) = delete;

    static int calls() { return calls_; }

private:
    static inline std::function<void(int)> act_;
    static inline int calls_ = 0;
};

constexpr std::size_t two_pieces = (std::size_t{1} << 20) + 100;

// Half of the old text and half of the new one is no version of the file.
TEST(EngineMappedFile, AFileSavedWhileItIsReadIsReadAgain) {
    const TempDir dir;
    dir.write("large.ts", pattern(two_pieces));
    const std::string saved(two_pieces + 7, 'z');
    const Meddler meddler([&](int call) {
        if (call == 2) {
            dir.write("large.ts", saved);
        }
    });
    const auto file = MappedFile::open_beneath(dir.path(), "large.ts");
    ASSERT_TRUE(file.has_value()) << file.error().what();
    EXPECT_TRUE(file.value().view() == saved) << file.value().view().size() << " bytes";
    EXPECT_EQ(Meddler::calls(), 4);
}

TEST(EngineMappedFile, AFileCutToNothingWhileItIsReadIsEmpty) {
    const TempDir dir;
    const auto path = dir.write("large.ts", pattern(two_pieces));
    const Meddler meddler([&](int call) {
        if (call == 2) {
            std::filesystem::resize_file(path, 0);
        }
    });
    const auto file = MappedFile::open_beneath(dir.path(), "large.ts");
    ASSERT_TRUE(file.has_value()) << file.error().what();
    EXPECT_EQ(file.value().view(), "");
}

// A log that is written without a pause is read as it is: there is no moment to wait for.
TEST(EngineMappedFile, AFileThatIsAlwaysWrittenIsReadThreeTimesAtMost) {
    const TempDir dir;
    const auto path = dir.write("app.log", "one\n");
    const Meddler meddler(
        [&](int call) { std::filesystem::resize_file(path, static_cast<std::size_t>(4 + call)); });
    const auto file = MappedFile::open_beneath(dir.path(), "app.log");
    ASSERT_TRUE(file.has_value()) << file.error().what();
    EXPECT_TRUE(file.value().view().starts_with("one\n"));
    EXPECT_EQ(Meddler::calls(), 3);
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
    auto opened = MappedFile::map(dir.write("big.txt", contents));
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
    EXPECT_NE(std::string(file.error().what()).find(ulsp::core::path_to_utf8(missing)),
              std::string::npos);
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

#if defined(__linux__)
// Reading a page the system cannot give is a signal: who maps a file asks first.
TEST(EngineMappedFile, APageThatIsGoneIsKnownBeforeItIsRead) {
    if (!ulsp::test::pages_can_be_asked_for()) {
        GTEST_SKIP() << "before Linux 5.14 nobody can ask: no MADV_POPULATE_READ";
    }
    const TempDir dir;
    const auto page = static_cast<std::size_t>(::sysconf(_SC_PAGESIZE));
    const auto size = MappedFile::mmap_threshold * 4 + 3;
    const auto path = dir.write("cache.bin", pattern(size));
    const auto file = MappedFile::map(path);
    ASSERT_TRUE(file.has_value()) << file.error().what();
    EXPECT_TRUE(file.value().readable());
    std::filesystem::resize_file(path, 2 * page);
    EXPECT_FALSE(file.value().readable());
    EXPECT_TRUE(file.value().readable(0, 2 * page));
    EXPECT_TRUE(file.value().readable(page + 1, page - 1));
    EXPECT_FALSE(file.value().readable(page + 1, page));
    EXPECT_FALSE(file.value().readable(size - 1, 1));
    EXPECT_TRUE(file.value().readable(size, 0));
    EXPECT_TRUE(file.value().readable(size - 1, 2)) << "past the mapping: not its to say";
    const auto copy = MappedFile::open(path);
    ASSERT_TRUE(copy.has_value());
    std::filesystem::resize_file(path, 0);
    EXPECT_TRUE(copy.value().readable());
}
#endif

} // namespace
