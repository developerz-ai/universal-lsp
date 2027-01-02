// `rm -rf ~/.cache/ulsp` under a daemon: it answers on, it is still the one process that writes
// that cache, and the index is on disk again for the next command, without an edit to ask for it.
#include "../core/temp_dir.hpp"
#include "engine/cache/checkpoint.hpp"
#include "engine/index/queries.hpp"
#include "engine/session/cache_writer.hpp"
#include "engine/session/workspace_registry.hpp"
#include "engine/watch/null_watcher.hpp"
#include "repo_fixture.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
using session::CacheRole;

constexpr auto deadline = 60s;

class DeletedCacheTest : public testing::Test {
protected:
    DeletedCacheTest() { test::make_chain_repo(repo(), "alpha", 40); }

    fs::path repo() const { return scratch_.path() / "a"; }

    session::RegistryOptions options() {
        session::RegistryOptions o;
        o.host.registry = &analysis::parse::LanguageRegistry::builtin();
        o.host.clock = &clock_;
        o.host.cache_env.xdg_cache_home = (scratch_.path() / "cache").string();
        o.host.watcher = [](const fs::path&) { return std::make_unique<watch::NullWatcher>(); };
        o.host.threads = 2;
        o.host.tick = 5ms;
        return o;
    }

    /// How many symbols the checkpoint there has of that name; nullopt without one.
    static std::optional<std::size_t> saved(const fs::path& cache_dir, std::string_view name) {
        try {
            const auto loaded = cache::load_checkpoint(cache_dir, {});
            std::size_t out = 0;
            const auto& table = loaded.state.model->table;
            for (analysis::index::Row row = 0; row < table.size(); ++row) {
                out += table.live(row) && table.name(row) == name ? 1U : 0U;
            }
            return out;
        } catch (const cache::CacheRejected&) {
            return std::nullopt;
        }
    }

    /// As `rm -rf` does, which reports an error and goes on when the host makes something anew in
    /// what is being deleted.
    static void remove_under_it(const fs::path& dir) {
        std::error_code ignored;
        fs::remove_all(dir, ignored);
    }

    /// The next `ulsp` finds the index, whole, and nobody asked for it to be there.
    static bool saved_again(const fs::path& cache_dir) {
        return test::wait_until([&] { return saved(cache_dir, "alphaFn7") == 1U; });
    }

    test::TempDir scratch_;
    core::FakeClock clock_;
};

TEST_F(DeletedCacheTest, IsWrittenAnewByTheOneThatWroteIt) {
    session::WorkspaceRegistry registry(options());
    const session::Lease lease = registry.acquire(repo());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    const fs::path cache_dir = lease.host().status().cache_dir;
    ASSERT_TRUE(saved_again(cache_dir));

    remove_under_it(cache_dir.parent_path());
    ASSERT_TRUE(saved_again(cache_dir))
        << "the next `ulsp` finds no index, and is told that this process builds it";
    // The deletion may have come by the lock after the index was written anew. Then the host's next
    // tick makes another; settled is after that tick, which first makes the file and then locks it.
    ASSERT_TRUE(
        test::wait_until([&] { return fs::exists(cache_dir / session::writer_lock_file); }));
    const auto settled = lease.host().settle({}, deadline);
    ASSERT_FALSE(settled.timed_out);
    EXPECT_EQ(lease.host().status().role, CacheRole::writer);
    session::CacheWriterLock other(cache_dir);
    EXPECT_FALSE(other.try_acquire()) << "two would write there";
    EXPECT_EQ(indexer::resolve_symbol(*settled.snapshot, "alphaFn7").size(), 1U);
    EXPECT_EQ(lease.host().status().reloads, 0U) << "what it had in memory was good";
}

// It is written anew while the deletion is still at it, which then takes the new index by the
// name of the old one, and leaves the lock.
TEST_F(DeletedCacheTest, SoIsTheIndexAlone) {
    session::WorkspaceRegistry registry(options());
    const session::Lease lease = registry.acquire(repo());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    const fs::path cache_dir = lease.host().status().cache_dir;
    for (int i = 0; i < 3; ++i) {
        ASSERT_TRUE(saved_again(cache_dir)) << i;
        fs::remove(cache_dir / cache::index_file);
    }
    EXPECT_TRUE(saved_again(cache_dir));
}

// Nor does it give up when the directory cannot be made at first: no request may ever come.
TEST_F(DeletedCacheTest, IsWrittenAnewAsSoonAsItCanBe) {
    const fs::path file = scratch_.path() / "host.log";
    core::Logger log(core::LogConfig{.file = file}, clock_);
    auto o = options();
    o.host.log = &log;
    session::WorkspaceRegistry registry(std::move(o));
    const session::Lease lease = registry.acquire(repo());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    const fs::path cache_dir = lease.host().status().cache_dir;
    ASSERT_TRUE(saved_again(cache_dir));

    const fs::path home = scratch_.path() / "cache";
    std::error_code ec;
    while (!fs::is_regular_file(home, ec)) { // it makes the directory anew between the two
        remove_under_it(home);
        std::ofstream(home) << "in the way";
    }
    const auto complaints = [&] {
        std::stringstream lines;
        lines << std::ifstream(file).rdbuf();
        const std::string text = lines.str();
        std::size_t n = 0;
        for (auto at = text.find("not yet"); at != std::string::npos;
             at = text.find("not yet", at + 1)) {
            ++n;
        }
        return n;
    };
    ASSERT_TRUE(test::wait_until([&] { return complaints() > 0; }));
    const auto told = complaints();
    static_cast<void>(lease.host().settle({}, deadline)); // some ticks more
    EXPECT_EQ(complaints(), told) << "once, not at every tick";
    fs::remove(home);
    EXPECT_TRUE(saved_again(cache_dir));
    EXPECT_EQ(lease.host().status().role, CacheRole::writer);
}

// Nor when the disk is full by then: the one before is gone, so there is none until one is written.
TEST_F(DeletedCacheTest, IsWrittenAnewOnceTheDiskHasRoom) {
    std::atomic<bool> full = false;
    std::atomic<int> tries = 0;
    auto o = options();
    o.host.checkpoint_fault = [&](std::string_view step) {
        if (step == "write" && full) {
            throw core::IoError("test::disk", "no space, try " + std::to_string(++tries),
                                "free some");
        }
    };
    session::WorkspaceRegistry registry(std::move(o));
    const session::Lease lease = registry.acquire(repo());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    const fs::path cache_dir = lease.host().status().cache_dir;
    ASSERT_TRUE(saved_again(cache_dir));

    // The host says so once it knows when to try again, and not before: the clock may go on then.
    const auto told = [&](std::string_view what) {
        return test::wait_until(
            [&] { return lease.host().status().problem.find(what) != std::string::npos; });
    };
    full = true;
    fs::remove(cache_dir / cache::index_file); // in one step, so that it is noticed once
    ASSERT_TRUE(told("no space, try 1"));
    clock_.advance(indexer::WorkspaceIndex::checkpoint_retry);
    ASSERT_TRUE(told("no space, try 2")) << "nobody asked again";
    full = false;
    clock_.advance(indexer::WorkspaceIndex::checkpoint_interval);
    EXPECT_TRUE(saved_again(cache_dir));
    EXPECT_TRUE(test::wait_until([&] { return lease.host().status().problem.empty(); }));
}

// A reader whose writer is gone too: there is no lock file to wait for.
TEST_F(DeletedCacheTest, OrByAReaderWhenNobodyElseIsThere) {
    session::WorkspaceRegistry registry(options());
    const session::Lease lease = registry.acquire(repo());
    const fs::path cache_dir = lease.host().status().cache_dir;
    fs::create_directories(cache_dir);
    session::CacheWriterLock writer(cache_dir);
    ASSERT_TRUE(writer.try_acquire());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    ASSERT_EQ(lease.host().status().role, CacheRole::reader);
    remove_under_it(cache_dir);
    EXPECT_TRUE(saved_again(cache_dir));
    EXPECT_EQ(lease.host().status().role, CacheRole::writer);
}

// Another process was there between two ticks: it is the writer now, and this one follows it.
TEST_F(DeletedCacheTest, OrByTheOneThatCameFirst) {
    auto o = options();
    o.host.tick = 1h; // until a request comes
    session::WorkspaceRegistry registry(std::move(o));
    const session::Lease lease = registry.acquire(repo());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    const fs::path cache_dir = lease.host().status().cache_dir;
    ASSERT_TRUE(saved_again(cache_dir));
    // With the index there its writer is not done: it clears out what is stale and notes its use,
    // and Windows deletes no directory that somebody reads.
    ASSERT_TRUE(test::wait_until([&] {
        remove_under_it(cache_dir);
        return !fs::exists(cache_dir);
    }));
    fs::create_directories(cache_dir);
    session::CacheWriterLock other(cache_dir);
    ASSERT_TRUE(other.try_acquire());
    ASSERT_TRUE(test::wait_until([&] {
        static_cast<void>(lease.host().prepare({}, {}, deadline));
        return lease.host().status().role == CacheRole::reader;
    }));
    EXPECT_FALSE(fs::exists(cache_dir / cache::index_file)) << "written beside the writer";
}

} // namespace
