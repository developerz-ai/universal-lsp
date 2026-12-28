// Files whose stat does not show that they changed, through a real workspace on the real file
// system: those read within moments of being saved, which are looked at a second time
// (Workspace::look_again), and those whose size and mtime were put back. No clock but the
// test's; the rule itself is racy_clean_test.cpp's.
#include "../core/temp_dir.hpp"
#include "engine/core/hash.hpp"
#include "engine/workspace/workspace.hpp"
#include "fake_watcher.hpp"
#include "saved_files.hpp"

#include <gtest/gtest.h>

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/stat.h>
#endif

#include <array>
#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <vector>

namespace ulsp::test {
namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

class LookAgain : public testing::Test {
protected:
    void save(const std::string& path, const std::string& text) const { dir_.write(path, text); }

    workspace::Workspace open(workspace::FileTable seed = {}) {
        return {dir_.path(),
                pool_,
                clock_,
                fake_watcher(kernel_),
                workspace::GitEnv{dir_.path() / "no-home", {}},
                std::move(seed)};
    }

    static std::size_t unproven(const workspace::Workspace& ws) {
        std::size_t out = 0;
        for (std::uint32_t row = 0; row < ws.files().rows(); ++row) {
            const core::FileId file(row);
            const bool proven = ws.files().unchanged(file, ws.files().stat(file));
            EXPECT_EQ(proven, ws.files().signature(file) != 0);
            out += proven ? 0U : 1U;
        }
        return out;
    }

    /// Every batch there is, by size.
    static std::vector<std::size_t> batches(workspace::Workspace& ws) {
        std::vector<std::size_t> out;
        while (const auto files = ws.look_again()) {
            out.push_back(files);
        }
        return out;
    }

    TempDir dir_;
    core::BackgroundPool pool_{1};
    WallClock clock_;
    FakeKernel kernel_;
};

TEST_F(LookAgain, EachSavedFileIsReadOnceMoreInBatchesAndIsNoChange) {
    for (int i = 0; i < 150; ++i) {
        save("f" + std::to_string(i) + ".c", "int a;");
    }
    auto ws = open();
    const auto epoch = ws.epoch();
    ASSERT_EQ(unproven(ws), 150U);
    EXPECT_EQ(batches(ws), std::vector<std::size_t>{}) << "the window is not over";
    clock_.pass(1min);
    EXPECT_EQ(batches(ws), (std::vector<std::size_t>{64, 64, 22}));
    EXPECT_EQ(unproven(ws), 0U);
    EXPECT_EQ(ws.proofs(), 1U) << "one publication for all of them";

    clock_.pass(1h);
    ws.pump(0ms);
    EXPECT_EQ(batches(ws), std::vector<std::size_t>{}) << "nothing was saved since";
    EXPECT_EQ(ws.proofs(), 1U);
    EXPECT_EQ(ws.epoch(), epoch);
    EXPECT_TRUE(ws.settle(epoch).changed.empty());
}

TEST_F(LookAgain, ABatchOfLargeFilesIsSmaller) {
    for (int i = 0; i < 12; ++i) {
        save("f" + std::to_string(i) + ".c", std::string(std::size_t{900} << 10U, '\n'));
    }
    auto ws = open();
    ASSERT_EQ(unproven(ws), 12U);
    clock_.pass(1min);
    EXPECT_EQ(batches(ws), (std::vector<std::size_t>{4, 4, 4}))
        << "a fifth 900 KiB file would exceed the 4 MiB budget";
    EXPECT_EQ(unproven(ws), 0U);
}

// The watcher did not tell of it, and its size and mtime do not either.
TEST_F(LookAgain, AWriteThatWasMissedIsFoundAndTakenIn) {
    save("a.c", "one");
    save("b.c", "one");
    auto ws = open();
    const auto epoch = ws.epoch();
    save_unseen(dir_.path() / "a.c", "two");
    clock_.pass(1min);
    EXPECT_EQ(batches(ws), std::vector<std::size_t>{2});
    EXPECT_EQ(unproven(ws), 1U);
    EXPECT_EQ(ws.settle(epoch).changed, std::vector<std::string>{"a.c"});
    EXPECT_EQ(ws.files().hash(*ws.files().find("a.c")), core::hash128("two"));
    EXPECT_EQ(batches(ws), std::vector<std::size_t>{});
}

// `chmod`, or the same bytes saved again: no change to anyone, and yet another stat. What is
// proven has to be the one the file has now, or every scan opens it from then on.
TEST_F(LookAgain, OneThatWasOnlyTouchedIsProvenByTheStatItHasNow) {
    save("a.c", "one");
    auto ws = open();
    const auto epoch = ws.epoch();
    save_unseen(dir_.path() / "a.c", "one");
    clock_.pass(1min);
    EXPECT_EQ(batches(ws), std::vector<std::size_t>{1});
    EXPECT_TRUE(ws.settle(epoch).changed.empty());
    const auto on_disk = workspace::detail::stat_path(dir_.path() / "a.c").value().value().stat;
    EXPECT_TRUE(ws.files().unchanged(*ws.files().find("a.c"), on_disk));
}

// The one thread that reads writes the file first: after the first look or before it, which
// the test cannot tell and which must make no difference.
TEST_F(LookAgain, AWriteWhileItLooksIsNotTakenForWhatWasIndexed) {
    save("a.c", "one");
    auto ws = open();
    clock_.pass(1min);
    const auto write = pool_.submit(std::uint64_t{1} << 40U, [&](const std::stop_token&) {
        save_unseen(dir_.path() / "a.c", "two");
    });
    EXPECT_EQ(batches(ws), std::vector<std::size_t>{1});
    write.wait();
    EXPECT_EQ(unproven(ws), 1U);
    EXPECT_EQ(ws.settle().changed, std::vector<std::string>{"a.c"});
}

TEST_F(LookAgain, OneThatIsGoneIsTakenInAndNotAskedForAgain) {
    save("a.c", "one");
    save("b.c", "one");
    auto ws = open();
    fs::remove(dir_.path() / "a.c");
    fs::create_directory(dir_.path() / "a.c");
    clock_.pass(1min);
    EXPECT_EQ(batches(ws), std::vector<std::size_t>{2});
    EXPECT_EQ(ws.settle().changed, std::vector<std::string>{"a.c"});
    clock_.pass(1min);
    EXPECT_EQ(batches(ws), std::vector<std::size_t>{});
}

TEST_F(LookAgain, TheClockSetBackIsNoticedBeforeTheNextAnswer) {
    save("a.c", "one");
    auto ws = open();
    const auto epoch = ws.epoch();
    clock_.pass(1min);
    ASSERT_EQ(batches(ws), std::vector<std::size_t>{1});
    const auto proofs = ws.proofs();
    clock_.pass(1h);
    ws.pump(0ms);
    EXPECT_EQ(ws.proofs(), proofs) << "forward is what clocks do";
    clock_.set_back(1h + 59s);
    clock_.pass(30s); // and nobody asked while it went by the time of the write again
    EXPECT_TRUE(ws.settle(epoch).changed.empty());
    EXPECT_EQ(unproven(ws), 1U);
    EXPECT_NE(ws.proofs(), proofs) << "who has a snapshot hears of it";
    EXPECT_EQ(batches(ws), std::vector<std::size_t>{1});
    EXPECT_EQ(unproven(ws), 0U);
}

// Saved by one process, and the clock was set back before the next began: how far, and what was
// written since, nobody knows. Every file is read once.
TEST_F(LookAgain, ATableFromLaterThanNowProvesNothing) {
    save("a.c", "one");
    clock_.pass(1h);
    auto saved = open().files().stored();
    ASSERT_EQ(saved.size(), 1U);
    saved[0].hash = core::hash128("two"); // which shows whether it is read
    const auto changed = [&] {
        return open(workspace::FileTable::restore(saved)).settle(workspace::Epoch(0)).changed;
    };
    EXPECT_TRUE(changed().empty()) << "its stat shows that it is what was read";
    clock_.set_back(30min);
    EXPECT_EQ(changed(), std::vector<std::string>{"a.c"});
}

/// Ways to change a file that leave its size and its mtime as they were.
const std::map<std::string, std::function<void(const fs::path&, const std::string&)>> unseen_ways =
    {
        {"written, and the mtime put back (`touch -r`, `cp -p` over it)", save_unseen},
        {"another file moved over it (`mv`, an atomic save, `git checkout`)",
         [](const fs::path& file, const std::string& text) {
             const fs::path other = file.string() + ".other";
             in_another_moment(file, [&] {
                 std::ofstream(other, std::ios::binary) << text;
                 fs::last_write_time(other, fs::last_write_time(file));
                 fs::rename(other, file);
             });
         }},
        {"removed, and written anew with the old mtime (an archive unpacked)",
         [](const fs::path& file, const std::string& text) {
             const auto written = fs::last_write_time(file);
             in_another_moment(file, [&] {
                 fs::remove(file);
                 std::ofstream(file, std::ios::binary) << text;
                 fs::last_write_time(file, written);
             });
         }},
};

// No event told of it, and it came long after the file was proven unchanged.
TEST_F(LookAgain, ARescanFindsWhatNeitherSizeNorMtimeShows) {
    for (const auto& [how, change] : unseen_ways) {
        SCOPED_TRACE(how);
        save("a.c", "one");
        save("b.c", "one");
        clock_.pass(1h);
        auto ws = open();
        ASSERT_EQ(unproven(ws), 0U);
        const auto epoch = ws.epoch();
        const auto before = *ws.files().find("a.c");
        const auto stat = ws.files().stat(before);
        change(dir_.path() / "a.c", "two");
        kernel_.overflow();
        EXPECT_EQ(ws.settle(epoch).changed, std::vector<std::string>{"a.c"});
        EXPECT_EQ(ws.files().hash(before), core::hash128("two"));
        EXPECT_EQ(ws.files().stat(before).size, stat.size);
        EXPECT_EQ(ws.files().stat(before).mtime_ns, stat.mtime_ns) << "or this shows nothing";
    }
}

#if !defined(_WIN32)
// More nanoseconds than an int64 holds: `touch -d 3000-01-01`.
TEST_F(LookAgain, AFileFromTheFarFutureIsReadAndNotTrusted) {
    save("a.c", "one");
    const timespec then{.tv_sec = 32'503'680'000, .tv_nsec = 0};
    const std::array times{then, then};
    if (::utimensat(AT_FDCWD, (dir_.path() / "a.c").c_str(), times.data(), 0) != 0) {
        GTEST_SKIP() << "this file system has no such time";
    }
    clock_.pass(1h);
    auto ws = open();
    EXPECT_EQ(ws.files().hash(*ws.files().find("a.c")), core::hash128("one"));
    EXPECT_GT(ws.files().stat(*ws.files().find("a.c")).mtime_ns,
              clock_.wall_now().time_since_epoch() / 1ns);
    EXPECT_EQ(unproven(ws), 1U);
    EXPECT_EQ(batches(ws), std::vector<std::size_t>{}) << "nor read again and again";
}
#endif

} // namespace
} // namespace ulsp::test
