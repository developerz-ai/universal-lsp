// Incremental integration after a warm start: the committer restores the
// resolver and the materializer from the cache's RESOLVE section and
// re-resolves only the files a change can affect. Pinned by counters, and by
// answers equal to a fresh index of the same tree.
#include "engine/cache/facts_codec.hpp"
#include "engine/watch/watcher.hpp"
#include "index_fixture.hpp"

namespace ulsp::test {
namespace {

class IncrementalTest : public IndexFixture {
protected:
    void checkpoint_cold() {
        auto index = open();
        index->settle();
        ASSERT_TRUE(index->checkpoint().has_value());
    }

    /// Answers of a from-scratch index of the current tree.
    std::pair<std::string, std::string> fresh() {
        auto index = open(options(scratch_.path() / ("fresh-" + std::to_string(++fresh_))));
        const auto report = index->settle();
        return {edges(*report.snapshot), symbols(*report.snapshot)};
    }

    int fresh_ = 0;
};

TEST_F(IncrementalTest, AWarmEditThatKeepsEveryNameReResolvesOnlyThatFile) {
    checkpoint_cold();
    spit(repo() / "src/log.ts", slurp(repo() / "src/log.ts") + "\n// a comment\n");
    auto warm = open();
    const auto report = warm->settle();
    EXPECT_EQ(report.changed, 1U);
    EXPECT_TRUE(report.apply.restored);
    EXPECT_FALSE(report.apply.materialized);
    EXPECT_EQ(report.apply.files_resolved, 1U);
    EXPECT_TRUE(report.apply.problems.empty()) << report.apply.problems.front();
    const auto [e, s] = fresh();
    EXPECT_EQ(edges(*report.snapshot), e);
    EXPECT_EQ(symbols(*report.snapshot), s);
}

TEST_F(IncrementalTest, RenamingADefinitionReResolvesItsDependentsOnly) {
    checkpoint_cold();
    std::string config = slurp(repo() / "src/config.ts");
    for (std::size_t at = 0; (at = config.find("parseConfig", at)) != std::string::npos;) {
        config.replace(at, 11, "readConfig");
    }
    spit(repo() / "src/config.ts", config);
    auto warm = open();
    const auto report = warm->settle();
    EXPECT_TRUE(report.apply.restored);
    // config.ts itself, and the files whose last resolution consulted
    // `parseConfig` or `readConfig`: main.ts and the config test. Not the
    // Python, Go or the other TypeScript files.
    EXPECT_EQ(report.apply.files_resolved, 3U);
    // The dependents' references were read from the cache for their
    // resolution alone: only the parsed file's facts stay in memory.
    std::size_t decoded = 0;
    for (const auto& record : report.snapshot->files()) {
        decoded += !record->is_config() && record->extracted->decoded() ? 1U : 0U;
    }
    EXPECT_EQ(decoded, 1U);
    const auto [e, s] = fresh();
    EXPECT_EQ(edges(*report.snapshot), e);
    EXPECT_EQ(symbols(*report.snapshot), s);
}

TEST_F(IncrementalTest, ACheckpointAfterARestoredEditRestoresAgain) {
    checkpoint_cold();
    spit(repo() / "pkg/store.py", slurp(repo() / "pkg/store.py") + "\ndef extra():\n    pass\n");
    {
        auto warm = open();
        EXPECT_TRUE(warm->settle().apply.restored);
        ASSERT_TRUE(warm->checkpoint().has_value());
    }
    spit(repo() / "go/main.go", slurp(repo() / "go/main.go") + "\n// again\n");
    auto again = open();
    const auto report = again->settle();
    EXPECT_TRUE(report.apply.restored);
    EXPECT_EQ(report.apply.files_resolved, 1U);
    const auto [e, s] = fresh();
    EXPECT_EQ(edges(*report.snapshot), e);
    EXPECT_EQ(symbols(*report.snapshot), s);
}

// The committer's graph is rebuilt from the cache, not loaded: a node id the
// saved graph issued and then removed must never be issued again.
TEST_F(IncrementalTest, ARestoredGraphNeverReusesANodeId) {
    checkpoint_cold();
    const std::string store = slurp(repo() / "pkg/store.py");
    const auto node_of = [](const indexer::IndexSnapshot& snap, std::string_view name) {
        const auto rows = indexer::resolve_symbol(snap, name);
        EXPECT_EQ(rows.size(), 1U) << name;
        return rows.empty() ? 0U : snap.symbols().node_id[rows.front()];
    };
    std::uint64_t extra = 0;
    for (const auto* body : {"\ndef extra():\n    pass\n", ""}) {
        spit(repo() / "pkg/store.py", store + body);
        auto warm = open();
        const auto report = warm->settle();
        EXPECT_TRUE(report.apply.restored);
        if (*body != '\0') {
            extra = node_of(*report.snapshot, "extra");
        }
        ASSERT_TRUE(warm->checkpoint().has_value());
    }
    spit(repo() / "pkg/store.py", store + "\ndef other():\n    pass\n");
    auto again = open();
    const auto report = again->settle();
    EXPECT_TRUE(report.apply.restored);
    EXPECT_GT(node_of(*report.snapshot, "other"), extra);
}

TEST_F(IncrementalTest, RemovingAFileAfterAWarmStartMatchesAFreshIndex) {
    checkpoint_cold();
    fs::remove(repo() / "src/log.ts");
    auto warm = open();
    const auto report = warm->settle();
    EXPECT_TRUE(report.apply.restored);
    EXPECT_EQ(report.apply.removed, 1U);
    const auto [e, s] = fresh();
    EXPECT_EQ(edges(*report.snapshot), e);
    EXPECT_EQ(symbols(*report.snapshot), s);
}

// An agent saving the same file again and again, with no didChange: the first
// save parses it in full and keeps the tree, every later one reparses against
// it. A cold index keeps no tree.
TEST_F(IncrementalTest, RepeatedSavesOfOneFileReparseIncrementallyAndMatchAFreshIndex) {
    auto o = options();
    o.watcher = [](const fs::path& root) { return watch::make_native_watcher(root); };
    auto index = open(std::move(o));
    index->settle();
    EXPECT_EQ(index->counters().incremental.load(), 0U);
    const std::string store = slurp(repo() / "pkg/store.py");
    spit(repo() / "pkg/store.py", store + "\ndef extra():\n    pass\n");
    EXPECT_EQ(index->settle().changed, 1U);
    EXPECT_EQ(index->counters().incremental.load(), 0U) << "the first save has no tree to reuse";
    spit(repo() / "pkg/store.py", "# head\n" + store + "\ndef extra():\n    return 2\n");
    const auto report = index->settle();
    EXPECT_EQ(report.changed, 1U);
    EXPECT_EQ(index->counters().incremental.load(), 1U);
    const auto [e, s] = fresh();
    EXPECT_EQ(edges(*report.snapshot), e);
    EXPECT_EQ(symbols(*report.snapshot), s);
}

TEST_F(IncrementalTest, PythonTailEditReusesFactsAndPublishesTheNewContent) {
    const std::string path = "tail.py";
    const std::string source = "def announce(*, label: str) -> str:\n"
                               "    \"\"\"caf\xc3\xa9 heading\"\"\"\n"
                               "    return label\n"
                               "\n"
                               "announce(label='\xf0\x9f\x98\x80')\n";
    spit(repo() / path, source);
    checkpoint_cold();

    auto o = options();
    o.watcher = [](const fs::path& root) { return watch::make_native_watcher(root); };
    auto warm = open(std::move(o));
    (void)warm->settle();
    spit(repo() / path, source + "\n# Initial local note\n");
    const auto first = warm->settle();
    EXPECT_EQ(first.parsed, 1U);
    EXPECT_EQ(first.reused, 0U);

    const std::string revised = source + "\n# Revised local note\n";
    spit(repo() / path, revised);
    const auto tail = warm->settle();
    EXPECT_EQ(tail.changed, 1U);
    EXPECT_EQ(tail.parsed, 0U);
    EXPECT_EQ(tail.reused, 1U);
    EXPECT_EQ(warm->counters().incremental.load(), 1U);
    EXPECT_EQ(edges(*tail.snapshot), edges(*first.snapshot));
    EXPECT_EQ(symbols(*tail.snapshot), symbols(*first.snapshot));
    const auto encoded = [&](const indexer::IndexSnapshot& snapshot) {
        const auto file = snapshot.file_index(path);
        EXPECT_TRUE(file.has_value());
        const auto& record = *snapshot.files()[file.value()];
        EXPECT_EQ(record.content, core::hash128(revised));
        EXPECT_EQ(record.extracted->key.content, record.content);
        cache::ByteWriter out;
        cache::encode_extracted(out, *record.extracted);
        return out.take();
    };
    auto fresh = open(options(scratch_.path() / "fresh-tail"));
    EXPECT_EQ(encoded(*tail.snapshot), encoded(*fresh->settle().snapshot));
    EXPECT_LT(first.snapshot->status().epoch, tail.snapshot->status().epoch);

    ASSERT_TRUE(warm->checkpoint().has_value());
    warm.reset();
    auto restored = open();
    restored->load_answers();
    EXPECT_EQ(encoded(*tail.snapshot), encoded(*restored->snapshot()));
}
} // namespace
} // namespace ulsp::test
