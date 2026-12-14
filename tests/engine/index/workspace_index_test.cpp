// The integration core end to end on a real multi-language workspace:
// cold index, incremental edits, warm start from the cache, and the
// supersession rule for files that change mid-flight.
#include "../workspace/fake_watcher.hpp"
#include "engine/index/reference_sites.hpp"
#include "index_fixture.hpp"

#include <atomic>
#include <stop_token>

namespace ulsp::test {
namespace {

using indexer::LoadReport;

/// Whether `send(mode=1)` in keyword_use.py binds a parameter of `send`.
bool binds_mode(const indexer::IndexSnapshot& snap) {
    const auto file = snap.file_index("keyword_use.py").value();
    const auto& refs = snap.files()[file]->extracted->facts().refs;
    return refs.keyword_labels.size() == 1 &&
           indexer::keyword_parameter(snap, file, refs.keyword_labels[0]).has_value();
}

TEST_F(IndexFixture, PythonKeywordEligibilitySurvivesWarmSync) {
    const auto target = repo() / "keyword_target.py";
    spit(target, "def send(mode=1, **kwargs):\n    return mode\n");
    spit(repo() / "keyword_use.py",
         "from keyword_target import send\ndef use():\n    return send(mode=1)\n");
    {
        auto index = open();
        ASSERT_TRUE(binds_mode(*index->settle().snapshot));
        ASSERT_TRUE(index->checkpoint().has_value());
    }
    {
        auto index = open();
        index->load_answers();
        ASSERT_TRUE(binds_mode(*index->snapshot()));
        spit(target, "def send(mode=1, /, **kwargs):\n    return mode\n");
        EXPECT_FALSE(binds_mode(*index->settle().snapshot));
        ASSERT_TRUE(index->checkpoint().has_value());
    }
    auto index = open();
    index->load_answers();
    EXPECT_FALSE(binds_mode(*index->snapshot()));
    spit(target, "def send(mode=1, **kwargs):\n    return mode\n");
    EXPECT_TRUE(binds_mode(*index->settle().snapshot));
}

TEST_F(IndexFixture, PythonParameterSitesSkipANestedFunctionsOwnBinding) {
    spit(repo() / "nested.py", "def f(x):\n    def inner():\n        x = 1\n        return x\n"
                               "    return x\ncall = f(x=0)\n");
    auto index = open();
    const auto snap = index->settle().snapshot;
    const auto file = snap->file_index("nested.py").value();
    const auto& refs = snap->files()[file]->extracted->facts().refs;
    ASSERT_EQ(refs.keyword_labels.size(), 1U);
    const auto parameter = indexer::keyword_parameter(*snap, file, refs.keyword_labels[0]);
    ASSERT_TRUE(parameter.has_value());
    std::vector<std::uint32_t> lines;
    for (const auto& site : indexer::parameter_sites(*snap, *parameter)) {
        lines.push_back(site.line);
    }
    EXPECT_EQ(lines, (std::vector<std::uint32_t>{4, 5})); // f's return and the label
}

// The facts do not record `nonlocal`, so a nested function that assigns the
// name is not proven to touch the parameter: its uses are omitted, never
// guessed (parameter rename stays refused for this reason).
TEST_F(IndexFixture, PythonParameterSitesOmitANonlocalRebinding) {
    spit(repo() / "rebind.py", "def f(x):\n    def inner():\n        nonlocal x\n"
                               "        x = 1\n    return x\ncall = f(x=0)\n");
    auto index = open();
    const auto snap = index->settle().snapshot;
    const auto file = snap->file_index("rebind.py").value();
    const auto& refs = snap->files()[file]->extracted->facts().refs;
    ASSERT_EQ(refs.keyword_labels.size(), 1U);
    const auto parameter = indexer::keyword_parameter(*snap, file, refs.keyword_labels[0]);
    ASSERT_TRUE(parameter.has_value());
    std::vector<std::uint32_t> lines;
    for (const auto& site : indexer::parameter_sites(*snap, *parameter)) {
        lines.push_back(site.line);
    }
    EXPECT_EQ(lines, (std::vector<std::uint32_t>{4, 5}));
}

TEST_F(IndexFixture, ColdIndexResolvesAcrossFilesAndLanguages) {
    auto index = open();
    const auto report = index->settle();
    const auto& snap = *report.snapshot;
    EXPECT_EQ(report.changed, 10U); // 9 sources + README (markdown)
    EXPECT_GT(report.parsed, 0U);
    EXPECT_TRUE(snap.status().reconciled);
    EXPECT_TRUE(snap.status().pending.empty());
    const std::string e = edges(snap);
    EXPECT_NE(e.find("src/main.ts:main -calls-> src/config.ts:parseConfig"), std::string::npos)
        << e;
    EXPECT_NE(e.find("pkg/service.py:serve -calls-> pkg/store.py:open_store"), std::string::npos)
        << e;
    EXPECT_NE(e.find("go/main.go:main -calls-> go/main.go:greet"), std::string::npos) << e;
    EXPECT_TRUE(index->complete());
}

TEST_F(IndexFixture, AnEditIntegratesOnlyThatFile) {
    auto index = open();
    index->settle();
    spit(repo() / "src/config.ts",
         slurp(repo() / "src/config.ts") + "\nexport function reload(): void {}\n");
    // A batch verb reconciles by walking; a fresh index over the same cache does that.
    index.reset();
    index = open();
    const auto report = index->settle();
    EXPECT_EQ(report.changed, 1U);
    EXPECT_EQ(report.parsed, 1U);
    EXPECT_EQ(indexer::resolve_symbol(*report.snapshot, "reload").size(), 1U);
}

TEST_F(IndexFixture, ASymbolSpecTakesTheLanguagesOwnQualifier) {
    spit(repo() / "native/store.cpp", "namespace app {\nclass Vault {};\n} // namespace app\n"
                                      "namespace other {\nclass Vault {};\n} // namespace other\n");
    auto index = open();
    const auto& snap = *index->settle().snapshot;
    for (const auto* spec : {"app::Vault", "app.Vault", "native/store.cpp:app::Vault"}) {
        const auto rows = indexer::resolve_symbol(snap, spec);
        ASSERT_EQ(rows.size(), 1U) << spec;
        EXPECT_EQ(snap.symbols().qualified_name(rows.front()), "app::Vault") << spec;
    }
    EXPECT_EQ(indexer::resolve_symbol(snap, "Vault").size(), 2U);
}

// An exact stored name wins over the other spelling of the qualifier: with a
// Python `app.Vault` beside the C++ `app::Vault`, each spec names its own.
TEST_F(IndexFixture, AnExactQualifiedNameWinsOverTheOtherSpelling) {
    spit(repo() / "native/store.cpp",
         "class Vault {};\nnamespace app {\nclass Vault {};\n} // namespace app\n");
    spit(repo() / "pkg/vaults.py", "class app:\n    class Vault:\n        pass\n");
    auto index = open();
    const auto& snap = *index->settle().snapshot;
    for (const auto* spec : {"app.Vault", "app#Vault"}) {
        const auto rows = indexer::resolve_symbol(snap, spec);
        ASSERT_EQ(rows.size(), 1U) << spec;
        EXPECT_EQ(snap.symbols().path(rows.front()), "pkg/vaults.py") << spec;
    }
    for (const auto* spec : {"app::Vault", "::app::Vault", "native/store.cpp:::app::Vault"}) {
        const auto rows = indexer::resolve_symbol(snap, spec);
        ASSERT_EQ(rows.size(), 1U) << spec;
        EXPECT_EQ(snap.symbols().path(rows.front()), "native/store.cpp") << spec;
    }
    const auto global = indexer::resolve_symbol(snap, "::Vault");
    ASSERT_EQ(global.size(), 1U);
    EXPECT_EQ(snap.symbols().qualified_name(global.front()), "Vault");
}

TEST_F(IndexFixture, ASymbolSpecTakesTheLongestIndexedPathPrefix) {
#ifdef _WIN32
    GTEST_SKIP() << "`:` is not a file-name character on Windows";
#endif
    spit(repo() / "lib.cpp", "namespace app {\nclass Shelf {};\n} // namespace app\n");
    spit(repo() / "lib.cpp:store.cpp", "namespace app {\nclass Shelf {};\n} // namespace app\n");
    auto index = open();
    const auto& snap = *index->settle().snapshot;
    const auto rows = indexer::resolve_symbol(snap, "lib.cpp:store.cpp:app::Shelf");
    ASSERT_EQ(rows.size(), 1U);
    EXPECT_EQ(snap.symbols().path(rows.front()), "lib.cpp:store.cpp");
}

TEST_F(IndexFixture, WarmStartAnswersWithoutParsingAndEqualsTheColdIndex) {
    std::string cold_edges;
    std::string cold_symbols;
    {
        auto index = open();
        const auto report = index->settle();
        cold_edges = edges(*report.snapshot);
        cold_symbols = symbols(*report.snapshot);
        ASSERT_TRUE(index->checkpoint().has_value());
    }
    auto warm = open();
    EXPECT_EQ(warm->load_report().source, LoadReport::Source::own);
    EXPECT_EQ(warm->snapshot()->symbol_count(), 0U); // nothing decoded yet
    warm->load_answers();
    // Answers flow before any walk: the published snapshot is the checkpoint.
    EXPECT_FALSE(warm->snapshot()->status().reconciled);
    EXPECT_EQ(edges(*warm->snapshot()), cold_edges);
    EXPECT_EQ(symbols(*warm->snapshot()), cold_symbols);
    const auto report = warm->settle();
    EXPECT_EQ(report.changed, 0U);
    EXPECT_EQ(warm->counters().parsed.load(), 0U);
    EXPECT_TRUE(report.snapshot->status().reconciled);
    EXPECT_FALSE(warm->dirty());
}

TEST_F(IndexFixture, ACachedCppClassStillResolvesAnInheritedMemberDuringAnEdit) {
    spit(repo() / "native/owner.hpp", "struct Base { int run() { return 1; } };\n"
                                      "struct Child : Base {};\n");
    {
        auto cold = open();
        cold->settle();
        ASSERT_TRUE(cold->checkpoint().has_value());
    }

    spit(repo() / "native/use.cpp", "#include \"owner.hpp\"\n"
                                    "int probe(Child& child) { return child.run(); }\n");
    auto warm = open();
    const auto report = warm->settle();
    ASSERT_EQ(report.parsed, 1U);
    const auto& snap = *report.snapshot;
    const auto owner = snap.file_index("native/owner.hpp");
    ASSERT_TRUE(owner.has_value());
    EXPECT_FALSE(snap.files()[*owner]->extracted->decoded());
    const auto e = edges(snap);
    EXPECT_NE(e.find("native/use.cpp:probe -calls-> native/owner.hpp:Base::run"), std::string::npos)
        << e;
}

TEST_F(IndexFixture, ACachedJavaScriptClassStillResolvesSuperAfterABaseEdit) {
    spit(repo() / "script/base.js", "export class Base { old() {} }\n");
    spit(repo() / "script/child.js",
         "import { Base } from './base.js';\n"
         "export class Child extends Base { use() { super.run(); } }\n");
    {
        auto cold = open();
        cold->settle();
        ASSERT_TRUE(cold->checkpoint().has_value());
    }

    spit(repo() / "script/base.js", "export class Base { run() {} }\n");
    auto warm = open();
    const auto report = warm->settle();
    ASSERT_EQ(report.parsed, 1U);
    const auto& snap = *report.snapshot;
    const auto child = snap.file_index("script/child.js");
    ASSERT_TRUE(child.has_value());
    EXPECT_FALSE(snap.files()[*child]->extracted->decoded());
    const auto e = edges(snap);
    EXPECT_NE(e.find("script/child.js:Child.use -calls-> script/base.js:Base.run"),
              std::string::npos)
        << e;
}

TEST_F(IndexFixture, WarmStartReportsPendingFilesUntilSettled) {
    {
        auto index = open();
        index->settle();
        index->checkpoint();
    }
    spit(repo() / "pkg/extra.py", "def extra():\n    return 2\n");
    auto warm = open();
    warm->reconcile();
    EXPECT_EQ(warm->snapshot()->status().pending, std::vector<std::string>{"pkg/extra.py"});
    EXPECT_TRUE(indexer::resolve_symbol(*warm->snapshot(), "extra").empty());
    const auto report = warm->settle();
    EXPECT_EQ(report.changed, 1U);
    EXPECT_TRUE(report.snapshot->status().pending.empty());
    EXPECT_EQ(indexer::resolve_symbol(*report.snapshot, "extra").size(), 1U);
}

TEST_F(IndexFixture, AnEditAfterAWarmStartMatchesAFreshIndex) {
    {
        auto index = open();
        index->settle();
        index->checkpoint();
    }
    spit(repo() / "src/main.ts", "import { defaults } from \"./config\";\n\n"
                                 "export function main(): void {\n  defaults();\n}\n");
    auto warm = open();
    const auto incremental = warm->settle();
    EXPECT_EQ(incremental.changed, 1U);
    warm.reset();

    auto fresh_options = options(scratch_.path() / "fresh-cache");
    auto fresh = open(std::move(fresh_options));
    const auto full = fresh->settle();
    EXPECT_EQ(edges(*incremental.snapshot), edges(*full.snapshot));
    EXPECT_EQ(symbols(*incremental.snapshot), symbols(*full.snapshot));
}

TEST_F(IndexFixture, RemovingAFileDropsItsSymbolsAndEdges) {
    auto index = open();
    index->settle();
    index->checkpoint();
    index.reset();
    fs::remove(repo() / "src/log.ts");
    index = open();
    const auto report = index->settle();
    EXPECT_EQ(report.changed, 1U);
    EXPECT_TRUE(indexer::resolve_symbol(*report.snapshot, "restart").empty());
    EXPECT_EQ(edges(*report.snapshot).find("src/log.ts"), std::string::npos);
}

TEST_F(IndexFixture, WatcherEventsIntegrateOnPump) {
    FakeKernel kernel;
    auto o = options();
    o.watcher = [&kernel](const fs::path&) { return fake_watcher(kernel); };
    auto index = open(std::move(o));
    index->settle();
    const auto before = index->epoch();
    spit(repo() / "go/extra.go", "package main\n\nfunc extra() {}\n");
    kernel.path("go/extra.go");
    index->settle(); // settle flushes queued events without the debounce wait
    EXPECT_EQ(index->epoch(), before + 1);
    EXPECT_EQ(indexer::resolve_symbol(*index->snapshot(), "extra").size(), 1U);
}

TEST_F(IndexFixture, LargeJsonIsAFileNodeNotASymbolPerKey) {
    std::string big = "{";
    for (int i = 0; i < 5000; ++i) {
        big += "\"key" + std::to_string(i) + "\": " + std::to_string(i) + ",\n";
    }
    big += "\"last\": 0}\n";
    ASSERT_GT(big.size(), std::size_t{64} << 10);
    spit(repo() / "data/snapshot.json", big);
    spit(repo() / "data/small.json", "{\"name\": 1}\n");
    auto index = open();
    const auto report = index->settle();
    const auto& snap = *report.snapshot;
    const std::uint32_t big_file =
        snap.file_index("data/snapshot.json").value_or(indexer::kNoIndex);
    ASSERT_NE(big_file, indexer::kNoIndex);
    EXPECT_TRUE(snap.files()[big_file]->extracted->summary().unparsed);
    EXPECT_TRUE(snap.rows_of_file(big_file).empty());
    EXPECT_NE(snap.file_node(big_file), indexer::kNoIndex);      // still a file node
    EXPECT_EQ(indexer::resolve_symbol(snap, "name").size(), 1U); // small JSON keeps its keys
}

TEST_F(IndexFixture, OneFailingFileIsMarkedFailedAndTheRestIndexes) {
    auto o = options();
    o.extract_fault = [](const std::string& path) {
        if (path == "pkg/store.py") {
            throw core::InvariantError("test", "boom in " + path, "none");
        }
    };
    {
        auto index = open(std::move(o));
        const auto report = index->settle();
        EXPECT_EQ(report.changed, 10U);
        EXPECT_EQ(report.failed, 1U);
        EXPECT_TRUE(index->complete());
        const auto& snap = *report.snapshot;
        const auto file = snap.file_index("pkg/store.py");
        ASSERT_TRUE(file.has_value());
        const auto& failed = *snap.files()[*file]->extracted;
        EXPECT_NE(failed.failure.find("boom in pkg/store.py"), std::string::npos) << failed.failure;
        EXPECT_TRUE(snap.rows_of_file(*file).empty());
        EXPECT_NE(snap.file_node(*file), indexer::kNoIndex);          // still a file node
        EXPECT_EQ(indexer::resolve_symbol(snap, "serve").size(), 1U); // the rest indexed
        ASSERT_TRUE(index->checkpoint().has_value());
    }
    // The failure and its reason survive a warm start.
    auto warm = open();
    warm->load_answers();
    const auto snap = warm->snapshot();
    const auto file = snap->file_index("pkg/store.py");
    ASSERT_TRUE(file.has_value());
    EXPECT_NE(snap->files()[*file]->extracted->failure.find("boom"), std::string::npos);
}

TEST_F(IndexFixture, CheckpointIsSkippedWhenNothingChanged) {
    auto index = open();
    index->settle();
    EXPECT_TRUE(index->checkpoint().has_value());
    EXPECT_FALSE(index->checkpoint().has_value());
    EXPECT_FALSE(index->maybe_checkpoint().has_value());
}

// An agent rewriting files streams edits; each integrated one used to write a
// full checkpoint (compacted read model, rebuilt search, new pack), and that
// churn grew a long-lived process's RSS by MiBs a minute (the nightly soak).
// The cadence is docs/engine/cache.md's: the first complete index at once, then
// at most every `checkpoint_interval` while dirty.
TEST_F(IndexFixture, AnEditStormCheckpointsAtTheIntervalNotPerEdit) {
    core::FakeClock clock;
    FakeKernel kernel;
    auto o = options();
    o.clock = &clock;
    o.watcher = [&kernel](const fs::path&) { return fake_watcher(kernel); };
    auto index = open(std::move(o));
    index->settle();
    ASSERT_TRUE(index->maybe_checkpoint().has_value()) << "the first complete index: at once";
    const auto sequence = index->checkpoint_sequence();
    const std::string log = slurp(repo() / "src/log.ts");
    for (int i = 0; i < 10; ++i) {
        spit(repo() / "src/log.ts", log + "\n// edit " + std::to_string(i) + "\n");
        kernel.path("src/log.ts");
        ASSERT_EQ(index->settle().changed, 1U);
        EXPECT_FALSE(index->maybe_checkpoint().has_value()) << "edit " << i;
    }
    EXPECT_EQ(index->checkpoint_sequence(), sequence);
    EXPECT_TRUE(index->dirty());
    clock.advance(indexer::WorkspaceIndex::checkpoint_interval);
    EXPECT_TRUE(index->maybe_checkpoint().has_value());
    EXPECT_FALSE(index->dirty());
}

TEST_F(IndexFixture, TheFirstCompleteIndexCheckpointsAtOnceEvenInsideTheInterval) {
    core::FakeClock clock;
    auto o = options();
    o.clock = &clock;
    auto index = open(std::move(o));
    index->reconcile();
    index->integrate_first({"src/log.ts"});
    ASSERT_FALSE(index->complete());
    ASSERT_TRUE(index->checkpoint().has_value()) << "a partial index, checkpointed";
    const auto sequence = index->checkpoint_sequence();
    index->settle();
    ASSERT_TRUE(index->complete());
    // The clock stands still: the interval has not passed since that checkpoint.
    EXPECT_TRUE(index->maybe_checkpoint().has_value())
        << "readers and reloads start from the first complete checkpoint";
    EXPECT_GT(index->checkpoint_sequence(), sequence);
}

TEST_F(IndexFixture, AWarmStartFromACompleteCheckpointWaitsForTheInterval) {
    core::FakeClock clock;
    auto o = options();
    o.clock = &clock;
    {
        auto cold = open(o);
        cold->settle();
        ASSERT_TRUE(cold->checkpoint().has_value());
    }
    // Loaded warm, the cache is as fresh as a checkpoint just written.
    spit(repo() / "src/log.ts", slurp(repo() / "src/log.ts") + "\n// edit\n");
    auto warm = open(o);
    ASSERT_EQ(warm->settle().changed, 1U);
    EXPECT_TRUE(warm->dirty());
    EXPECT_FALSE(warm->maybe_checkpoint().has_value());
    clock.advance(indexer::WorkspaceIndex::checkpoint_interval);
    EXPECT_TRUE(warm->maybe_checkpoint().has_value());
}

TEST_F(IndexFixture, ShutdownCheckpointsADirtyIndex) {
    {
        auto index = open();
        index->settle();
    } // destructor checkpoints
    auto warm = open();
    EXPECT_EQ(warm->load_report().source, LoadReport::Source::own);
}

TEST_F(IndexFixture, AStopDuringExtractionSkipsWhatIsQueuedAndKeepsEveryFilePending) {
    std::stop_source stop;
    std::atomic<std::size_t> started{0};
    auto o = options();
    o.stop = stop.get_token();
    o.extract_fault = [&](const std::string&) {
        ++started;
        stop.request_stop(); // the session closes while the first files parse
    };
    auto index = open(std::move(o));
    index->reconcile();
    const auto pending = index->snapshot()->status().pending;
    ASSERT_GT(pending.size(), pool_.size());
    EXPECT_THROW(static_cast<void>(index->settle()), core::Cancelled);
    EXPECT_LE(started.load(), pool_.size()) << "only what was already running may run";
    EXPECT_FALSE(index->complete());
    EXPECT_FALSE(index->dirty());
    EXPECT_EQ(index->snapshot()->files().size(), 0U);
}

// What a session that closes mid-index leaves behind: its finished chunks, and
// a cache the next session completes. A checkpoint's file table lists every
// file seen, so "nothing changed on disk" must not read as "nothing to do".
TEST_F(IndexFixture, AnIndexStoppedPartWayIsCompletedByTheNextOne) {
    {
        std::stop_source stop;
        auto o = options();
        o.stop = stop.get_token();
        auto index = open(std::move(o));
        index->reconcile();
        index->integrate_first({"src/log.ts"});
        stop.request_stop();
        EXPECT_THROW(static_cast<void>(index->settle()), core::Cancelled);
    } // the final checkpoint still runs
    auto next = open();
    EXPECT_EQ(next->load_report().source, LoadReport::Source::own);
    next->reconcile();
    next->load_answers();
    EXPECT_FALSE(next->complete());
    EXPECT_FALSE(next->snapshot()->status().pending.empty());
    const auto resumed = next->settle();
    EXPECT_TRUE(next->complete());
    EXPECT_EQ(resumed.parsed + 1, resumed.snapshot->files().size()) << "all but log.ts";
    auto fresh = open(options(scratch_.path() / "fresh-cache"));
    const auto full = fresh->settle();
    EXPECT_EQ(symbols(*resumed.snapshot), symbols(*full.snapshot));
    EXPECT_EQ(edges(*resumed.snapshot), edges(*full.snapshot));
}

TEST_F(IndexFixture, MemoryOnlyIndexWritesNothing) {
    auto o = options();
    o.cache_dir.reset();
    auto index = open(std::move(o));
    index->settle();
    EXPECT_FALSE(index->checkpoint().has_value());
    EXPECT_TRUE(fs::is_empty(cache()));
}

} // namespace
} // namespace ulsp::test
