// A reader whose writer publishes checkpoints this binary cannot read. After an
// upgrade, the old daemon serves its own sessions until they end and keeps the
// writer lock of every workspace they use; what it checkpoints is in its own
// format. The new daemon's workspace must index on its own instead of waiting
// for those checkpoints, keep that index when the old writer publishes again,
// and write from it when the old writer leaves. Found by `bin/qa daemon-soak`:
// with an old session open, the new daemon held 47 of 2737 files, for as long
// as that session lived.
#include "../core/temp_dir.hpp"
#include "engine/cache/checkpoint.hpp"
#include "engine/index/queries.hpp"
#include "engine/session/cache_writer.hpp"
#include "engine/session/workspace_registry.hpp"
#include "engine/watch/null_watcher.hpp"
#include "repo_fixture.hpp"

#include <gtest/gtest.h>

#include <fstream>
#include <memory>
#include <sstream>
#include <string>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

constexpr auto deadline = 60s;

class UnreadableWriterTest : public testing::Test {
protected:
    fs::path repo(const std::string& name) const { return scratch_.path() / name; }

    session::RegistryOptions options() {
        session::RegistryOptions o;
        o.host.registry = &analysis::parse::LanguageRegistry::builtin();
        o.host.clock = &clock_;
        o.host.log = &log_;
        o.host.cache_env.xdg_cache_home = (scratch_.path() / "cache").string();
        o.host.watcher = [](const fs::path&) { return std::make_unique<watch::NullWatcher>(); };
        o.host.threads = 2;
        o.host.tick = 5ms;
        o.host.first_chunk = 16;
        o.host.integrate_all_below = 8; // the request integrates what it needs, not the repo
        return o;
    }

    static bool readable(const fs::path& cache_dir) {
        try {
            const cache::CheckpointReader reader(cache_dir);
            return true;
        } catch (const cache::CacheRejected&) {
            return false;
        }
    }

    std::string log_text() const {
        std::ifstream in(scratch_.path() / "ulsp.log");
        std::stringstream text;
        text << in.rdbuf();
        return text.str();
    }

    test::TempDir scratch_;
    core::FakeClock clock_;
    core::Logger log_{core::LogConfig{scratch_.path() / "ulsp.log"}, clock_};
};

TEST_F(UnreadableWriterTest, IndexesOnItsOwnKeepsItsIndexAndWritesFromItWhenTheWriterLeaves) {
    test::make_chain_repo(repo("a"), "alpha", 200);
    session::WorkspaceRegistry registry(options());
    const session::Lease lease = registry.acquire(repo("a"));
    const fs::path cache_dir = lease.host().status().cache_dir;

    // The old daemon: it holds the writer lock and has checkpointed in its format.
    fs::create_directories(cache_dir);
    auto old_writer = std::make_unique<session::CacheWriterLock>(cache_dir);
    ASSERT_TRUE(old_writer->try_acquire());
    test::write_file(cache_dir / "index.ulix", "an index of another version\n");
    ASSERT_FALSE(readable(cache_dir));

    // One request loads the workspace as a reader; nothing else asks for anything.
    ASSERT_TRUE(lease.host().prepare({}, {}, deadline).snapshot);
    ASSERT_EQ(lease.host().status().role, session::CacheRole::reader);
    ASSERT_TRUE(test::wait_until([&] { return lease.host().status().files_pending == 0; }))
        << lease.host().status().files_pending << " files never indexed: waiting for checkpoints "
        << "this binary cannot read";

    // The old daemon checkpoints again while it still holds the lock: the host sees it
    // and keeps the index built here. Only then does the old daemon exit.
    test::write_file(cache_dir / "index.ulix", "a later index of another version\n");
    ASSERT_TRUE(test::wait_until([&] {
        return log_text().find("kept this process's index") != std::string::npos;
    })) << "the host never handled the checkpoint published under the lock:\n"
        << log_text();
    ASSERT_EQ(lease.host().status().role, session::CacheRole::reader);
    EXPECT_EQ(lease.host().status().reloads, 0U) << "reopened a cache it cannot read";
    old_writer.reset();
    ASSERT_TRUE(
        test::wait_until([&] { return lease.host().status().role == session::CacheRole::writer; }));
    EXPECT_EQ(lease.host().status().reloads, 0U) << "reopened a cache it cannot read";
    EXPECT_TRUE(test::wait_until([&] { return readable(cache_dir); }))
        << "the new writer never replaced the checkpoint it cannot read";
    const auto settled = lease.host().settle({}, deadline);
    ASSERT_FALSE(settled.timed_out);
    EXPECT_FALSE(indexer::resolve_symbol(*settled.snapshot, "alphaFn199").empty());
}

} // namespace
