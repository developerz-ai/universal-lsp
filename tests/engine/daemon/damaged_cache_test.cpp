// One project's cache is damaged in a way no checksum shows: its entries decode
// lazily, so the failure surfaces inside a later edit, a later query, the
// background. That project is rebuilt from source; the process lives and the
// project beside it never notices (docs/engine/cache.md). The platform's watcher:
// an edit is only met once something reports it.
#include "../core/temp_dir.hpp"
#include "../index/damaged_cache.hpp"
#include "engine/cache/byte_codec.hpp"
#include "engine/index/queries.hpp"
#include "engine/session/workspace_registry.hpp"
#include "repo_fixture.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
using session::HostState;

constexpr auto deadline = 60s;

class DamagedCacheTest : public testing::Test {
protected:
    fs::path repo(const std::string& name) const { return scratch_.path() / name; }

    session::RegistryOptions options() {
        session::RegistryOptions o;
        o.host.registry = &analysis::parse::LanguageRegistry::builtin();
        o.host.clock = &clock_;
        o.host.cache_env.xdg_cache_home = (scratch_.path() / "cache").string();
        o.host.threads = 2;
        o.host.tick = 5ms;
        return o;
    }

    /// Both repositories cached, `a`'s cache damaged.
    void SetUp() override {
        test::make_chain_repo(repo("a"), "alpha", 30);
        test::make_chain_repo(repo("b"), "beta", 30);
        session::WorkspaceRegistry registry(options());
        const session::Lease a = registry.acquire(repo("a"));
        const session::Lease b = registry.acquire(repo("b"));
        ASSERT_FALSE(a.host().settle({}, deadline).timed_out);
        ASSERT_FALSE(b.host().settle({}, deadline).timed_out);
        cache_a_ = a.host().status().cache_dir;
        cached_epoch_ = a.host().status().epoch;
        a.host().evict().get();
        ASSERT_EQ(test::damage_facts(cache_a_), 30U) << "package.json holds no facts";
    }

    static bool finds(const indexer::SnapshotPtr& snap, const std::string& name) {
        return snap != nullptr && !indexer::resolve_symbol(*snap, name).empty();
    }

    fs::path cache_a_;
    std::uint64_t cached_epoch_ = 0;
    core::FakeClock clock_;
    test::TempDir scratch_;
};

// What 0.4.0 died of: an edit after a warm start re-resolves its importers.
TEST_F(DamagedCacheTest, AnEditRebuildsThatProjectAndTheOtherNeverNotices) {
    session::WorkspaceRegistry registry(options());
    const session::Lease a = registry.acquire(repo("a"));
    const session::Lease b = registry.acquire(repo("b"));
    ASSERT_TRUE(finds(a.host().prepare({}, {}, deadline).snapshot, "alphaFn7")) << "opens warm";
    ASSERT_TRUE(finds(b.host().prepare({}, {}, deadline).snapshot, "betaFn7"));
    const auto b_epoch = b.host().status().epoch;

    test::write_file(repo("a") / "src/d0/alpha_3.ts",
                     "export function renamedFn(n: number): number { return n; }\n");
    test::write_file(repo("a") / "src/new.ts", "export function freshOne(): void {}\n");
    const auto after = a.host().settle({}, deadline);
    ASSERT_FALSE(after.timed_out);
    EXPECT_EQ(after.snapshot->status().pending, 0U);
    EXPECT_EQ(after.snapshot->files().size(), 32U);
    EXPECT_TRUE(finds(after.snapshot, "renamedFn"));
    EXPECT_TRUE(finds(after.snapshot, "freshOne"));
    EXPECT_FALSE(finds(after.snapshot, "alphaFn3"));

    EXPECT_EQ(b.host().status().epoch, b_epoch);
    EXPECT_TRUE(b.host().status().problem.empty());
    EXPECT_EQ(b.host().unloads(), 0U);
}

// A question alone meets it, with nothing edited: that one fails, the next is
// answered from a rebuilt index. The index going live in the background reads the same
// facts, and may meet it first: then the question is asked of the index dropped for it.
TEST_F(DamagedCacheTest, AQuestionRebuildsItForTheNextOne) {
    session::WorkspaceRegistry registry(options());
    const session::Lease a = registry.acquire(repo("a"));
    const auto decode_all = [](const indexer::SnapshotPtr& snap) {
        for (const auto& record : snap->files()) {
            if (!record->is_config()) {
                static_cast<void>(record->extracted->facts());
            }
        }
    };
    const auto first = a.host().prepare({}, {}, deadline).snapshot;
    ASSERT_NE(first, nullptr);
    if (first->status().epoch == cached_epoch_) {
        EXPECT_THROW(decode_all(first), cache::CacheRejected);
    } else {
        EXPECT_NO_THROW(decode_all(first)) << "nothing of the cache is left in it";
    }
    const auto next = a.host().settle({}, deadline);
    ASSERT_FALSE(next.timed_out);
    EXPECT_EQ(next.snapshot->files().size(), 31U);
    EXPECT_EQ(next.snapshot->status().pending, 0U);
    EXPECT_NO_THROW(decode_all(next.snapshot));
    EXPECT_TRUE(finds(next.snapshot, "alphaFn3"));
}

} // namespace
