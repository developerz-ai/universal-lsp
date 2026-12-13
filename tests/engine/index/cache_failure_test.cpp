// The operating system refusing a checkpoint write: the previous index stays
// in place, and nothing the failed attempt opened stays open.
#include "../core/temp_dir.hpp"
#include "engine/cache/checkpoint.hpp"
#include "engine/cache/ulix.hpp"
#include "engine/core/error.hpp"
#include "engine/core/handles.hpp"

#include <fcntl.h>
#include <gtest/gtest.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <sys/time.h>

#include <csignal>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <utility>

namespace ulsp::test {
namespace {

namespace fs = std::filesystem;

std::ptrdiff_t open_descriptors() {
    return std::distance(fs::directory_iterator("/dev/fd"), fs::directory_iterator());
}

// flock has one failure a test can cause: a signal arriving while it waits for
// the holder. The timer repeats, so one always lands inside the wait.
TEST(EngineCacheFailure, AFailedCheckpointLockClosesItsDescriptor) {
    const TempDir dir;
    const core::UniqueFd holder(
        ::open((dir.path() / "lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600));
    ASSERT_TRUE(holder.valid());
    ASSERT_EQ(::flock(holder.get(), LOCK_EX), 0);
    cache::CheckpointState state;
    state.model = std::make_shared<indexer::ReadModel>();

    struct sigaction action {};

    struct sigaction previous {};

    action.sa_handler = [](int) {}; // without SA_RESTART
    ASSERT_EQ(::sigaction(SIGALRM, &action, &previous), 0);
    const itimerval tick{{0, 1000}, {0, 1000}};
    const itimerval off{};
    const auto before = open_descriptors();
    ASSERT_EQ(::setitimer(ITIMER_REAL, &tick, nullptr), 0);
    EXPECT_THROW(static_cast<void>(cache::write_checkpoint(dir.path(), std::move(state), {})),
                 core::IoError);
    ASSERT_EQ(::setitimer(ITIMER_REAL, &off, nullptr), 0);
    ASSERT_EQ(::sigaction(SIGALRM, &previous, nullptr), 0);
    EXPECT_EQ(open_descriptors(), before);
}

TEST(EngineCacheFailure, AFullDiskLeavesThePreviousFileAndNoTemporary) {
    const TempDir dir;
    const fs::path file = dir.path() / "index.ulix";
    cache::write_atomic(file, "old");

    struct sigaction ignore {};

    struct sigaction previous {};

    ignore.sa_handler = SIG_IGN; // the write then fails with EFBIG
    rlimit before{};
    ASSERT_EQ(::getrlimit(RLIMIT_FSIZE, &before), 0);
    ASSERT_EQ(::sigaction(SIGXFSZ, &ignore, &previous), 0);
    const rlimit small{4096, before.rlim_max};
    ASSERT_EQ(::setrlimit(RLIMIT_FSIZE, &small), 0);
    EXPECT_THROW(cache::write_atomic(file, std::string(1U << 20U, 'x')), core::IoError);
    ASSERT_EQ(::setrlimit(RLIMIT_FSIZE, &before), 0);
    ASSERT_EQ(::sigaction(SIGXFSZ, &previous, nullptr), 0);

    std::ifstream in(file, std::ios::binary);
    EXPECT_EQ(std::string(std::istreambuf_iterator<char>(in), {}), "old");
    EXPECT_EQ(std::distance(fs::directory_iterator(dir.path()), fs::directory_iterator()), 1);
}

} // namespace
} // namespace ulsp::test
