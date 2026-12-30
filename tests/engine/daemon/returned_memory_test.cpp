// What a loaded workspace frees goes back to the system, whichever thread it was
// allocated on (docs/engine/daemon.md, "Memory goes back"). The bulk pool extracts a
// workspace once and then sleeps; every save after that replaces facts one of its threads
// allocated, and the allocator holds them for that thread until it collects. The ten-minute
// soak read this as 5.6 MiB a minute, up to the size of the index's facts. Here it is
// counted in bytes, over saves of every file.
#include "../core/pool_gate.hpp"
#include "../core/temp_dir.hpp"
#include "../perf/heap_owners.hpp"
#include "engine/cache/location.hpp"
#include "engine/core/clock.hpp"
#include "engine/core/thread_pool.hpp"
#include "engine/session/cache_writer.hpp"
#include "engine/session/workspace_host.hpp"
#include "repo_fixture.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <latch>
#include <memory>
#include <string>

namespace ulsp::test {
namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

TEST(EngineBackgroundPool, EveryIdleWorkerIsToldToGiveItsHeapBack) {
    constexpr std::size_t workers = 3;
    constexpr std::size_t block = std::size_t{1} << 20;
    core::BackgroundPool pool(workers + 1);
    pool.submit(0, wait_for_stop); // while it runs the idle ones stay: at rest there is one
    std::array<std::unique_ptr<char[]>, workers> blocks;
    std::latch all(workers); // one task on each worker
    std::array<core::TaskHandle, workers> tasks;
    for (std::size_t i = 0; i < workers; ++i) {
        tasks.at(i) = pool.submit(0, [&, i](const std::stop_token&) {
            blocks.at(i) = std::make_unique<char[]>(block);
            all.arrive_and_wait();
        });
    }
    for (const auto& task : tasks) {
        task.wait();
    }
    // Each has collected for going idle before the blocks are freed: nothing else will.
    ASSERT_TRUE(wait_until([] { return perf::uncollected_bytes() < std::int64_t{block}; }));
    blocks = {};
    pool.release_free_heaps();
    EXPECT_TRUE(wait_until([] { return perf::uncollected_bytes() < std::int64_t{block}; }, 10s))
        << perf::uncollected_bytes() << " B are still held for sleeping workers";
}

class ReturnedMemoryTest : public testing::Test {
protected:
    static constexpr int files = 300; // more than a request integrates by itself: bulk work
    static_assert(files > static_cast<int>(indexer::WorkspaceIndex::bulk_batch));
    static constexpr int functions = 20;
    /// Measured, in five runs of each: at most 104 B. Without WorkspaceHost::return_memory()
    /// 5.2 to 7.6 MB after the saves, 3.0 to 4.0 MB after the reader's reopening.
    static constexpr std::int64_t budget = std::int64_t{1} << 20;

    fs::path repo() const { return scratch_.path() / "repo"; }

    session::HostOptions options() {
        session::HostOptions o;
        o.registry = &analysis::parse::LanguageRegistry::builtin();
        o.clock = &clock_; // stands still: no checkpoint comes due
        o.cache_env.xdg_cache_home = (scratch_.path() / "cache").string();
        o.threads = 4; // a checkpoint wakes one of the bulk pool's: the others sleep on
        o.tick = 5ms;
        return o;
    }

    static std::string path(int file) {
        return "src/d" + std::to_string(file / 20) + "/m" + std::to_string(file) + ".ts";
    }

    /// Files as they are, with a few dozen functions each: their facts outweigh whatever
    /// else a save allocates.
    void write_files(int count) const {
        for (int file = 0; file < count; ++file) {
            std::string text;
            for (int i = 0; i < functions; ++i) {
                const std::string name = "f" + std::to_string(file) + "_" + std::to_string(i);
                text += "/** Step " + std::to_string(i) + ". */\nexport function " + name +
                        "(count: number, label: string): number {\n" +
                        "  const total = count + label.length;\n" + "  return total > " +
                        std::to_string(i) + " ? total : count;\n}\n";
            }
            write_file(repo() / path(file), text);
        }
    }

    void save(int file) const {
        std::ofstream(repo() / path(file), std::ios::binary | std::ios::app) << "\n";
    }

    /// Whether no more than `budget` stays held for the pools' threads.
    static testing::AssertionResult given_back() {
        const bool returned = wait_until([] { return perf::uncollected_bytes() <= budget; }, 5s);
        const std::int64_t held = perf::uncollected_bytes();
        std::printf("held for sleeping threads: %lld B\n", static_cast<long long>(held));
        return (returned ? testing::AssertionSuccess() : testing::AssertionFailure())
               << held << " B are held for sleeping threads, budget " << budget;
    }

    core::FakeClock clock_;
    TempDir scratch_;
};

TEST_F(ReturnedMemoryTest, SavingEveryFileOnceLeavesNothingWithTheThreadsThatIndexedThem) {
    write_files(files);
    session::WorkspaceHost host(fs::canonical(repo()), options());
    ASSERT_FALSE(host.settle({}, 60s).timed_out);
    constexpr int at_once = 75; // enough for the host to act on after each
    for (int file = 0; file < files; file += at_once) {
        for (int i = file; i < file + at_once; ++i) {
            save(i);
        }
        ASSERT_FALSE(host.settle({}, 60s).timed_out);
    }
    EXPECT_TRUE(given_back());
}

// The writer is gone before anything is saved and its checkpoint is published a second time
// by hand: a writer that lived on would index every save as well, for nothing seen here.
TEST_F(ReturnedMemoryTest, AReaderThatReopensTheCacheGivesBackTheIndexItHad) {
    constexpr int saved = 120;
    write_files(saved);
    const fs::path root = fs::canonical(repo());
    {
        session::WorkspaceHost writer(root, options());
        ASSERT_FALSE(writer.settle({}, 60s).timed_out);
    }
    const fs::path cache = cache::cache_dir_for(root, options().cache_env);
    session::CacheWriterLock lock(cache);
    ASSERT_TRUE(lock.try_acquire());
    session::WorkspaceHost reader(root, options());
    for (int file = 0; file < saved; ++file) {
        save(file);
    }
    ASSERT_FALSE(reader.settle({}, 60s).timed_out); // facts of its own, on its own threads
    ASSERT_EQ(reader.status().role, session::CacheRole::reader);
    write_files(saved); // as the checkpoint has them: nothing is indexed after it is reopened
    fs::copy_file(cache / cache::index_file, cache / "again");
    fs::rename(cache / "again", cache / cache::index_file);
    ASSERT_TRUE(wait_until([&] { return reader.status().reloads == 1; }));
    EXPECT_TRUE(given_back());
}

} // namespace
} // namespace ulsp::test
