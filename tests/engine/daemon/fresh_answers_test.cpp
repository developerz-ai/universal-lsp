// What is on disk when a request arrives is in its answer, however long the
// watcher's debounce still has to run (docs/engine/filesystem-changes.md). The
// clock stands still and the watcher is the platform's own: no debounce ever
// elapses here, so whatever an answer holds, the request itself took in.
#include "../core/temp_dir.hpp"
#include "engine/index/queries.hpp"
#include "engine/session/workspace_registry.hpp"
#include "engine/watch/watcher.hpp"
#include "repo_fixture.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

constexpr auto deadline = 60s;

class FreshAnswersTest : public testing::Test {
protected:
    FreshAnswersTest() {
        test::make_chain_repo(root(), "alpha", 20);
        options_.host.registry = &analysis::parse::LanguageRegistry::builtin();
        options_.host.clock = &clock_;
        options_.host.cache_env.xdg_cache_home = (scratch_.path() / "cache").string();
        options_.host.threads = 2;
        options_.host.tick = 5ms;
    }

    fs::path root() const { return scratch_.path() / "repo"; }

    void write_new(int files) const {
        for (int i = 0; i < files; ++i) {
            const std::string n = std::to_string(i);
            test::write_file(root() / ("src/new/n" + n + ".ts"),
                             "export function freshFn" + n + "(): number { return " + n + "; }\n");
        }
    }

    static int found(const indexer::IndexSnapshot& snap, int files) {
        int n = 0;
        for (int i = 0; i < files; ++i) {
            n += indexer::resolve_symbol(snap, "freshFn" + std::to_string(i)).empty() ? 0 : 1;
        }
        return n;
    }

    core::FakeClock clock_;
    test::TempDir scratch_;
    session::RegistryOptions options_;
};

TEST_F(FreshAnswersTest, ARequestRightAfterABurstOfWritesSeesEveryFile) {
    session::WorkspaceRegistry registry(options_);
    const session::Lease lease = registry.acquire(root());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    for (const int files : {1, 200}) {
        write_new(files);
        fs::remove(root() / "src/d1/alpha_19.ts");
        const auto answer = lease.host().prepare({}, {}, deadline);
        ASSERT_FALSE(answer.timed_out);
        EXPECT_EQ(found(*answer.snapshot, files), files);
        EXPECT_TRUE(indexer::resolve_symbol(*answer.snapshot, "alphaFn19").empty());
        EXPECT_TRUE(answer.snapshot->status().pending.empty());
    }
}

// More than a request integrates in one go: what it asks for is in, and the
// answer counts the rest instead of passing for complete.
TEST_F(FreshAnswersTest, AfterAHugeBurstItSeesWhatItAskedForAndSaysWhatIsLeft) {
    options_.host.integrate_all_below = 16;
    options_.host.slots = nullptr;
    session::WorkspaceRegistry registry(options_);
    const session::Lease lease = registry.acquire(root());
    ASSERT_FALSE(lease.host().settle({}, deadline).timed_out);
    const auto slots = registry.options().host.slots;
    const auto one = slots->try_take(); // the background stays out of it
    const auto two = slots->try_take();
    write_new(100);
    const auto answer = lease.host().prepare({{}, "freshFn73"}, {}, deadline);
    ASSERT_FALSE(answer.timed_out);
    EXPECT_FALSE(indexer::resolve_symbol(*answer.snapshot, "freshFn73").empty());
    EXPECT_GT(answer.snapshot->status().pending.size(), 50U);
    EXPECT_EQ(lease.host().state(), session::HostState::indexing);
}

// Nobody asks: nothing is indexed while the burst goes on.
TEST_F(FreshAnswersTest, WithoutARequestABurstWaitsUntilItIsQuiet) {
    session::WorkspaceRegistry registry(options_);
    const session::Lease lease = registry.acquire(root());
    const auto before = lease.host().settle({}, deadline).snapshot->status().epoch;
    write_new(50);
    for (int i = 0; i < 5; ++i) {
        clock_.advance(1s); // a write a second: never quiet for long enough
        write_new(50 + i);
        (void)lease.host().status();
        std::this_thread::yield();
    }
    EXPECT_EQ(lease.host().latest()->status().epoch, before);
    clock_.advance(20s);
    EXPECT_TRUE(test::wait_until([&] { return found(*lease.host().latest(), 54) == 54; }));
    // One commit, and one more when the clock jumped before the host had read the
    // last write: that one is a batch of its own. Never one per round of writes.
    EXPECT_LE(lease.host().latest()->status().epoch, before + 2);
}

} // namespace
