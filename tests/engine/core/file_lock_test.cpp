// The lock between processes: exclusive, waited for, gone with its holder. Two holders in
// one process stand for two processes: a lock belongs to the file as it was opened.
#include "engine/core/error.hpp"
#include "engine/core/file_lock.hpp"
#include "temp_dir.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <thread>

namespace {

using ulsp::core::FileLock;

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

TEST(EngineFileLock, AFileThatCannotBeOpenedIsAnErrorAndNotABusyLock) {
    const ulsp::test::TempDir scratch;
    const auto path = scratch.path() / "nowhere" / "one.lock";
    EXPECT_THROW((void)FileLock::try_lock(path), ulsp::core::IoError);
    EXPECT_THROW((void)FileLock::lock(path), ulsp::core::IoError);
}

} // namespace
