// The operating system refusing a checkpoint write: the previous index stays
// in place, and nothing the failed attempt opened stays open.
#include "../core/temp_dir.hpp"
#include "engine/cache/checkpoint.hpp"
#include "engine/cache/ulix.hpp"
#include "engine/cache/usage.hpp"
#include "engine/core/error.hpp"

#include <gtest/gtest.h>
#include <sys/resource.h>

#include <csignal>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <utility>

namespace ulsp::test {
namespace {

namespace fs = std::filesystem;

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

} // namespace
} // namespace ulsp::test
