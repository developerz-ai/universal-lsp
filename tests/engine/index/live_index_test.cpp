// What of the committer's work reads the whole index, and when it runs: going live,
// which can be called off, and a PageRank that many small commits add up to, which
// waits for a checkpoint (docs/engine/concurrency.md).
#include "../workspace/fake_watcher.hpp"
#include "engine/cache/checkpoint.hpp"
#include "engine/index/live_index.hpp"
#include "index_fixture.hpp"

#include <stop_token>
#include <string>

namespace ulsp::test {
namespace {

using LiveIndexTest = IndexFixture;

TEST_F(LiveIndexTest, GoingLiveCanBeCalledOffAndBegunAgain) {
    {
        auto index = open();
        index->settle();
        ASSERT_TRUE(index->checkpoint().has_value());
    }
    const auto loaded = cache::load_checkpoint(cache(), {});
    indexer::LiveIndex live(fs::canonical(repo()).string(), registry_);
    live.adopt(loaded.state.model, loaded.resolutions, loaded.state.meta.node_end);
    std::stop_source closing;
    closing.request_stop();
    const auto stopped = live.prepare(closing.get_token());
    EXPECT_FALSE(stopped.restored || stopped.materialized);
    EXPECT_TRUE(stopped.problems.empty()) << stopped.problems.front().what;
    EXPECT_FALSE(live.live());
    EXPECT_TRUE(live.has_cached_resolutions()) << "as adopted as before";
    EXPECT_EQ(live.model(), loaded.state.model);
    EXPECT_TRUE(live.prepare().restored);
    EXPECT_TRUE(live.live());
}

TEST_F(LiveIndexTest, SmallCommitsThatAddUpAreRankedWithTheNextCheckpoint) {
    std::string calls = "from hub import often\n\n";
    for (int i = 0; i < 400; ++i) {
        calls += "def caller" + std::to_string(i) + "():\n    often()\n\n";
    }
    spit(repo() / "rank/hub.py", "def often():\n    pass\n\ndef seldom():\n    pass\n");
    spit(repo() / "rank/callers.py", calls);
    FakeKernel kernel;
    auto o = options();
    o.watcher = [&kernel](const fs::path&) { return fake_watcher(kernel); };
    auto index = open(std::move(o));
    index->settle();
    const auto score = [&index] {
        const auto snap = index->snapshot();
        const auto rows = snap->exact("seldom");
        EXPECT_EQ(rows.size(), 1U);
        return rows.empty() ? 0.0F : float{snap->symbols().pr_score[rows.front()]};
    };
    const float before = score();
    for (int i = 0; i < 12; ++i) { // each under 1% of the edges, together above it
        const std::string path = "rank/late" + std::to_string(i) + ".py";
        spit(repo() / path,
             "from hub import seldom\n\ndef late" + std::to_string(i) + "():\n    seldom()\n");
        kernel.path(path);
        ASSERT_EQ(index->settle().changed, 1U);
        EXPECT_EQ(score(), before) << "commit " << i << " ranked the whole graph";
    }
    ASSERT_TRUE(index->checkpoint().has_value());
    EXPECT_GT(score(), before);
}

} // namespace
} // namespace ulsp::test
