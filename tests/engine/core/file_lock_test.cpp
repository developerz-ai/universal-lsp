// The lock between processes: exclusive, waited for, gone with its holder. Two holders in
// one process stand for two processes: a lock belongs to the file as it was opened.
#include "engine/core/error.hpp"
#include "engine/core/file_lock.hpp"
#include "temp_dir.hpp"

#include <gtest/gtest.h>

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/file.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <unistd.h>

#include <csignal>
#endif

#include <atomic>
#include <filesystem>
#include <iterator>
#include <thread>

namespace {

using ulsp::core::FileLock;

#if !defined(_WIN32)
std::ptrdiff_t open_descriptors() {
    return std::distance(std::filesystem::directory_iterator("/dev/fd"),
                         std::filesystem::directory_iterator());
}
#endif

TEST(EngineFileLock, IsExclusiveAndFreeAgainWhenItsHolderIsGone) {
    const ulsp::test::TempDir scratch;
    const auto path = scratch.path() / "one.lock";
    auto lock = FileLock::try_lock(path);
    ASSERT_TRUE(lock);
    EXPECT_FALSE(FileLock::try_lock(path));
    lock.reset();
    EXPECT_TRUE(FileLock::try_lock(path)) << "the file stays; the lock does not";
}

TEST(EngineFileLock, OneThatWaitsHasItOnceTheHolderLetsGo) {
    const ulsp::test::TempDir scratch;
    const auto path = scratch.path() / "one.lock";
    auto held = FileLock::try_lock(path);
    ASSERT_TRUE(held);
    std::atomic<bool> released{false};
    bool after = false;
    std::jthread waiting([&] {
        const FileLock mine = FileLock::lock(path);
        after = released;
    });
    released = true;
    held.reset();
    waiting.join();
    EXPECT_TRUE(after);
}

// `rm -rf` of the directory: who comes later makes a file of its own, and the lock on the old
// one keeps nobody out.
TEST(EngineFileLock, KnowsWhenItsFileIsGone) {
    const ulsp::test::TempDir scratch;
    const auto path = scratch.path() / "one.lock";
    const auto old = FileLock::try_lock(path);
    ASSERT_TRUE(old);
    EXPECT_TRUE(old->is_of(path));
    std::filesystem::remove(path);
    EXPECT_FALSE(old->is_of(path));
    const auto later = FileLock::try_lock(path);
    ASSERT_TRUE(later);
    EXPECT_TRUE(later->is_of(path));
    EXPECT_FALSE(old->is_of(path)) << "another's now";
}

#if !defined(_WIN32)
// The holder deletes the file with its lock (cache/sweep.cpp) while somebody waits, who has the
// old one open.
TEST(EngineFileLock, OneThatWaitedForADeletedFileHasTheNewOne) {
    const ulsp::test::TempDir scratch;
    const auto path = scratch.path() / "one.lock";
    auto held = FileLock::try_lock(path);
    ASSERT_TRUE(held);
    const auto before = open_descriptors();
    std::jthread waiting([&] { EXPECT_TRUE(FileLock::lock(path).is_of(path)); });
    while (open_descriptors() == before) { // it has opened the file, and can get no further
        std::this_thread::yield();
    }
    std::filesystem::remove(path);
    held.reset();
    waiting.join();
    EXPECT_TRUE(std::filesystem::exists(path));
}

// Nor does a signal end the wait, as it does flock(2)'s.
#if defined(__linux__)
std::atomic<int> interruptions = 0;

} // namespace

/// In front of the C library's: the first `interruptions` calls end as a signal ends them. A real
/// one is no way to test it under ThreadSanitizer, which holds a handler back until the thread
/// makes a call that it knows, and flock is none.
extern "C" int flock(int file, int how) noexcept {
    if (interruptions > 0) {
        --interruptions;
        errno = EINTR;
        return -1;
    }
    return static_cast<int>(::syscall(SYS_flock, file, how));
}

namespace {

TEST(EngineFileLock, ASignalDoesNotEndTheWait) {
    const ulsp::test::TempDir scratch;
    const auto path = scratch.path() / "one.lock";
    interruptions = 3;
    const auto held = FileLock::lock(path);
    EXPECT_EQ(interruptions, 0);
    EXPECT_FALSE(FileLock::try_lock(path)) << "it has the lock, and not only stopped waiting";
}
#else
int holder = -1;
std::atomic<int> interruptions = 0;

TEST(EngineFileLock, ASignalDoesNotEndTheWait) {
    const ulsp::test::TempDir scratch;
    const auto path = scratch.path() / "one.lock";
    holder = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    ASSERT_EQ(::flock(holder, LOCK_EX), 0);

    struct sigaction action {};

    struct sigaction previous {};

    action.sa_handler = [](int) { // without SA_RESTART
        if (++interruptions == 3) {
            ::flock(holder, LOCK_UN);
        }
    };
    ASSERT_EQ(::sigaction(SIGALRM, &action, &previous), 0);
    const itimerval tick{{0, 1000}, {0, 1000}};
    const itimerval off{};
    ASSERT_EQ(::setitimer(ITIMER_REAL, &tick, nullptr), 0);
    EXPECT_NO_THROW((void)FileLock::lock(path));
    ASSERT_EQ(::setitimer(ITIMER_REAL, &off, nullptr), 0);
    ASSERT_EQ(::sigaction(SIGALRM, &previous, nullptr), 0);
    EXPECT_GE(interruptions, 3);
    ::close(holder);
}
#endif
#endif

TEST(EngineFileLock, AFileThatCannotBeOpenedIsAnErrorAndNotABusyLock) {
    const ulsp::test::TempDir scratch;
    const auto path = scratch.path() / "nowhere" / "one.lock";
    EXPECT_THROW((void)FileLock::try_lock(path), ulsp::core::IoError);
    EXPECT_THROW((void)FileLock::lock(path), ulsp::core::IoError);
}

} // namespace
