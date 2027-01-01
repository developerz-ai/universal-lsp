// The operating system refusing a checkpoint write: the previous index stays
// in place, and nothing the failed attempt opened stays open.
#include "engine/cache/checkpoint.hpp"
#include "engine/cache/ulix.hpp"
#include "engine/cache/usage.hpp"
#include "engine/core/error.hpp"
#include "index_fixture.hpp"

#include <gtest/gtest.h>
#include <sys/resource.h>

#include <algorithm>
#include <csignal>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::test {
namespace {

/// No file may grow past `bytes` while it lives, as on a disk that is full.
class FullDisk {
public:
    explicit FullDisk(rlim_t bytes) {
        struct sigaction ignore {};

        ignore.sa_handler = SIG_IGN; // the write then fails with EFBIG
        EXPECT_EQ(::getrlimit(RLIMIT_FSIZE, &before_), 0);
        EXPECT_EQ(::sigaction(SIGXFSZ, &ignore, &previous_), 0);
        const rlimit small{bytes, before_.rlim_max};
        EXPECT_EQ(::setrlimit(RLIMIT_FSIZE, &small), 0);
    }

    ~FullDisk() {
        EXPECT_EQ(::setrlimit(RLIMIT_FSIZE, &before_), 0);
        EXPECT_EQ(::sigaction(SIGXFSZ, &previous_, nullptr), 0);
    }

    FullDisk(const FullDisk&) = delete;
    FullDisk& operator=(const FullDisk&) = delete;

private:
    rlimit before_{};

    struct sigaction previous_ {};
};

std::ptrdiff_t open_descriptors() {
    return std::distance(fs::directory_iterator("/dev/fd"), fs::directory_iterator());
}

TEST(EngineCacheFailure, AFailedCheckpointLockClosesItsDescriptor) {
    const TempDir dir;
    fs::create_directory(dir.path() / "lock"); // so nobody can lock it
    cache::CheckpointState state;
    state.model = std::make_shared<indexer::ReadModel>();
    const auto before = open_descriptors();
    EXPECT_THROW(static_cast<void>(cache::write_checkpoint(dir.path(), std::move(state), {})),
                 core::IoError);
    EXPECT_EQ(open_descriptors(), before);
}

TEST(EngineCacheFailure, AFullDiskLeavesThePreviousFileAndNoTemporary) {
    const TempDir dir;
    const fs::path file = dir.path() / "index.ulix";
    cache::write_atomic(file, "old");

    {
        const FullDisk full(4096);
        EXPECT_THROW(cache::write_atomic(file, std::string(1U << 20U, 'x')), core::IoError);
    }
    std::ifstream in(file, std::ios::binary);
    EXPECT_EQ(std::string(std::istreambuf_iterator<char>(in), {}), "old");
    EXPECT_EQ(std::distance(fs::directory_iterator(dir.path()), fs::directory_iterator()), 1);
}

// It is tried again with every checkpoint: each try would leave another file on a full disk.
TEST(EngineCacheFailure, AFullDiskLeavesNoPartOfAStamp) {
    const TempDir dir;
    cache::UsageStamp stamp = [&] {
        const FullDisk full(8);
        return cache::UsageStamp(dir.path(), dir.path(), {});
    }();
    EXPECT_NE(stamp.problem(), "");
    EXPECT_TRUE(fs::is_empty(dir.path()));
    stamp.note_written({});
    EXPECT_EQ(stamp.problem(), "");
    EXPECT_TRUE(cache::read_usage(dir.path()).usage.has_value());
}

using CheckpointOnAFullDisk = IndexFixture;

// The disk is full at one byte or another of one file or another: each limit fails the first file
// that is longer, at that byte. Whatever it was, the next process answers from the index before,
// and the next checkpoint finds nothing in its way.
TEST_F(CheckpointOnAFullDisk, LeavesTheIndexBeforeWhereverItFills) {
    std::string before;
    {
        auto index = open();
        before = symbols(*index->settle().snapshot);
        ASSERT_TRUE(index->checkpoint().has_value());
    }
    const auto listed = [this] {
        std::vector<std::string> names;
        for (const auto& entry : fs::directory_iterator(cache())) {
            names.push_back(entry.path().filename().string());
        }
        std::ranges::sort(names);
        return names;
    };
    const auto files = listed();
    int failed = 0;
    rlim_t limit = 0;
    for (;; limit = limit * 3 / 2 + 1) {
        SCOPED_TRACE("no file over " + std::to_string(limit) + " bytes");
        spit(repo() / "go/more.go", "package main\n\nfunc more() {}\n");
        auto index = open();
        index->settle();
        auto full = std::make_unique<const FullDisk>(limit);
        try {
            ASSERT_TRUE(index->checkpoint().has_value()) << "one that failed says so";
            break;
        } catch (const core::IoError& e) {
            ++failed;
            EXPECT_NE(e.problem().find(cache().string()), std::string::npos) << e.problem();
        }
        index.reset(); // it tries once more, as every process that ends does
        full.reset();
        EXPECT_EQ(listed(), files);
        fs::remove(repo() / "go/more.go");
        auto next = open();
        next->load_answers();
        EXPECT_EQ(next->load_report().source, indexer::LoadReport::Source::own);
        EXPECT_EQ(next->load_report().discarded, "");
        EXPECT_EQ(symbols(*next->snapshot()), before);
    }
    EXPECT_GE(failed, 15);
    EXPECT_GT(limit, 2000) << "past every file of the checkpoint, the last one too";
    auto last = open();
    last->load_answers();
    EXPECT_EQ(last->load_report().discarded, "");
    EXPECT_EQ(indexer::resolve_symbol(*last->snapshot(), "more").size(), 1U);
}

} // namespace
} // namespace ulsp::test
