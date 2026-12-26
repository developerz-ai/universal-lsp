// Incremental integration after a warm start: the committer restores the
// resolver and the materializer from the cache's RESOLVE section and
// re-resolves only the files a change can affect. Pinned by counters, and by
// answers equal to a fresh index of the same tree.
#include "analysis/official_languages.hpp"
#include "engine/index/extract_job.hpp"
#include "engine/plugin/manifest.hpp"
#include "engine/watch/watcher.hpp"
#include "index_fixture.hpp"

#include <atomic>
#include <optional>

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

TEST_F(IncrementalTest, AWarmEditThatOnlyAddsACommentReResolvesNothing) {
    checkpoint_cold();
    spit(repo() / "src/log.ts", slurp(repo() / "src/log.ts") + "\n// a comment\n");
    auto warm = open();
    const auto report = warm->settle();
    EXPECT_EQ(report.changed, 1U);
    EXPECT_TRUE(report.apply.restored);
    EXPECT_FALSE(report.apply.materialized);
    EXPECT_EQ(report.apply.files_resolved, 0U);
    EXPECT_TRUE(report.apply.problems.empty()) << report.apply.problems.front().what;
    const auto [e, s] = fresh();
    EXPECT_EQ(edges(*report.snapshot), e);
    EXPECT_EQ(symbols(*report.snapshot), s);
}

TEST_F(IncrementalTest, RenamingADefinitionReResolvesItsDependentsOnly) {
    // One file of ten is garbage enough for a compaction, which reads them all.
    for (int i = 0; i < 20; ++i) {
        const auto name = "other" + std::to_string(i);
        spit(repo() / ("src/" + name + ".ts"),
             "export function " + name + "(): void {\n  " + name + "();\n}\n");
    }
    checkpoint_cold();
    std::string config = slurp(repo() / "src/config.ts");
    for (std::size_t at = 0; (at = config.find("parseConfig", at)) != std::string::npos;) {
        config.replace(at, 11, "readConfig");
    }
    spit(repo() / "src/config.ts", config);
    auto warm = open();
    const auto report = warm->settle();
    EXPECT_TRUE(report.apply.restored);
    EXPECT_FALSE(report.apply.compacted);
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

// Another file's stored edges name their targets by row, and a definition added
// above a target renumbers it: the caller's edges must follow, in the snapshot
// and in what the next start restores.
TEST_F(IncrementalTest, ADefinitionAddedAboveATargetKeepsTheEdgesIntoIt) {
    const std::string lib = "def first(): pass\ndef target(): pass\ndef last(): pass\n";
    const std::string use = "from rows.lib import target\ndef use(): target()\n";
    const std::string call = "rows/use.py:use -calls-> rows/lib.py:target\n";
    spit(repo() / "rows/lib.py", lib);
    spit(repo() / "rows/use.py", use);
    {
        auto o = options();
        o.watcher = [](const fs::path& root) { return watch::make_native_watcher(root); };
        auto index = open(std::move(o));
        EXPECT_NE(edges(*index->settle().snapshot).find(call), std::string::npos);
        spit(repo() / "rows/lib.py", "def added(): pass\n" + lib);
        auto report = index->settle();
        EXPECT_EQ(report.changed, 1U);
        EXPECT_EQ(edges(*report.snapshot), fresh().first);
        // Saved with a comment, the caller has its edges published again.
        spit(repo() / "rows/use.py", "# said\n" + use);
        report = index->settle();
        EXPECT_EQ(report.changed, 1U);
        EXPECT_EQ(edges(*report.snapshot), fresh().first);
        spit(repo() / "rows/lib.py", "def again(): pass\ndef added(): pass\n" + lib);
        EXPECT_EQ(index->settle().changed, 1U);
        ASSERT_TRUE(index->checkpoint().has_value());
    }
    // Any change makes the next start rebuild the graph from the checkpoint.
    spit(repo() / "rows/other.py", "def other(): pass\n");
    auto warm = open();
    const auto report = warm->settle();
    EXPECT_TRUE(report.apply.restored);
    EXPECT_NE(edges(*report.snapshot).find(call), std::string::npos);
    // The caller's edges, as the restored graph has them.
    spit(repo() / "rows/use.py", "# said again\n" + use);
    ASSERT_TRUE(warm->checkpoint().has_value());
    warm.reset();
    auto again = open();
    EXPECT_EQ(edges(*again->settle().snapshot), fresh().first);
}

// A .csproj is resolver config: one changed on disk, watched or found at the next
// start, re-resolves the C# files it decides the global usings of; one unchanged is
// restored from the cache with the files.
TEST_F(IncrementalTest, AChangedCsprojChangesWhatAGlobalUsingProves) {
    const std::string sdk = "<Project Sdk=\"Microsoft.NET.Sdk\"></Project>\n";
    const std::string sees = "<Project Sdk=\"Microsoft.NET.Sdk\"><ItemGroup>"
                             "<ProjectReference Include=\"../Lib/Lib.csproj\" />"
                             "</ItemGroup></Project>\n";
    const std::string removed = "<Project Sdk=\"Microsoft.NET.Sdk\"><ItemGroup>"
                                "<ProjectReference Include=\"../Lib/Lib.csproj\" />"
                                "<Compile Remove=\"GlobalUsings.cs\" /></ItemGroup></Project>\n";
    spit(repo() / "cs/Lib/Lib.csproj", sdk);
    spit(repo() / "cs/Lib/Store.cs",
         "namespace Shop { public class Store { public void Get() {} } }\n");
    spit(repo() / "cs/Lib/X.cs", "using Shop;\nnamespace Ext { public static class X {"
                                 " public static void Shout(this Store s) {} } }\n");
    spit(repo() / "cs/A/A.csproj", sees);
    spit(repo() / "cs/A/GlobalUsings.cs", "global using Ext;\n");
    const std::string app = "using Shop;\nnamespace App { class A {"
                            " void F(Store s) { s.Shout(); } } }\n";
    spit(repo() / "cs/A/App.cs", app);
    const auto call = [](const char* from, bool certain) {
        return std::string("cs/A/App.cs:App.A.") + from +
               (certain ? " -calls-> " : " -calls_candidate-> ") + "cs/Lib/X.cs:Ext.X.Shout\n";
    };
    {
        auto o = options();
        o.watcher = [](const fs::path& root) { return watch::make_native_watcher(root); };
        auto index = open(std::move(o));
        EXPECT_NE(edges(*index->settle().snapshot).find(call("F", true)), std::string::npos);
        spit(repo() / "cs/A/A.csproj", removed);
        const auto report = index->settle();
        EXPECT_NE(edges(*report.snapshot).find(call("F", false)), std::string::npos)
            << edges(*report.snapshot);
        EXPECT_EQ(edges(*report.snapshot), fresh().first);
        spit(repo() / "cs/A/A.csproj", sees);
        EXPECT_NE(edges(*index->settle().snapshot).find(call("F", true)), std::string::npos);
        ASSERT_TRUE(index->checkpoint().has_value());
    }
    // The project files unchanged, App.cs gains a call: resolved afresh, it is certain
    // only through the restored A.csproj (with no project known, a global using is a
    // candidate).
    spit(repo() / "cs/A/App.cs", "using Shop;\nnamespace App { class A {"
                                 " void F(Store s) { s.Shout(); }"
                                 " void G(Store s) { s.Shout(); } } }\n");
    {
        auto warm = open();
        const auto report = warm->settle();
        EXPECT_TRUE(report.apply.restored);
        EXPECT_NE(edges(*report.snapshot).find(call("G", true)), std::string::npos)
            << edges(*report.snapshot);
        EXPECT_EQ(edges(*report.snapshot), fresh().first);
        ASSERT_TRUE(warm->checkpoint().has_value());
    }
    // Changed while nothing watched: found at the next start.
    spit(repo() / "cs/A/A.csproj", removed);
    auto again = open();
    const auto report = again->settle();
    EXPECT_NE(edges(*report.snapshot).find(call("G", false)), std::string::npos);
    EXPECT_EQ(edges(*report.snapshot), fresh().first);
}

// The last definition of a file moves up when one above it goes: a stored row
// past the end would make the next start throw its cache away.
TEST_F(IncrementalTest, ADefinitionRemovedAboveATargetKeepsTheCacheUsable) {
    spit(repo() / "rows/lib.py", "def first(): pass\ndef target(): pass\n");
    spit(repo() / "rows/use.py", "from rows.lib import target\ndef use(): target()\n");
    {
        auto o = options();
        o.watcher = [](const fs::path& root) { return watch::make_native_watcher(root); };
        auto index = open(std::move(o));
        index->settle();
        spit(repo() / "rows/lib.py", "def target(): pass\n");
        EXPECT_EQ(index->settle().changed, 1U);
        ASSERT_TRUE(index->checkpoint().has_value());
    }
    spit(repo() / "rows/other.py", "def other(): pass\n");
    auto warm = open();
    const auto report = warm->settle();
    EXPECT_TRUE(report.apply.restored);
    EXPECT_TRUE(report.apply.problems.empty()) << report.apply.problems.front().what;
    EXPECT_EQ(edges(*report.snapshot), fresh().first);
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
    EXPECT_EQ(report.apply.files_resolved, 0U);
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
        return rows.empty() ? 0U : snap.model().node_id(rows.front());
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

// #257: what kind `void outer::client::notify() {}` is depends on another
// file: a function when `client` is a namespace, a method when it is a class.
// A save of that file retags it as a new node (ADR 0009) in a file that was not
// saved, whose record must name the new node; a checkpoint taken after it, and a
// start after an edit made while nothing ran, restore the node the graph has now.
TEST_F(IncrementalTest, ANodeWhoseKindASaveChangesIsRestoredWithItsNewNode) {
    const std::string space = "namespace outer { namespace client { void notify(); } }\n";
    const std::string cls = "namespace outer { struct client { static void notify(); }; }\n";
    spit(repo() / "native/client.hpp", space);
    spit(repo() / "native/impl.cpp", "#include \"client.hpp\"\nvoid outer::client::notify() {}\n"
                                     "void run() { outer::client::notify(); }\n");
    // The node of the definition, and whether any other row names `old`.
    const auto notify = [](const indexer::IndexSnapshot& snap, std::uint64_t old = 0) {
        const auto& t = snap.symbols();
        std::uint64_t node = 0;
        bool held = false;
        for (analysis::index::Row r = 0; r < t.size(); ++r) {
            if (!t.live(r)) {
                continue;
            }
            held = held || snap.model().node_id(r) == old;
            if (t.path(r) == "native/impl.cpp" && t.qualified_name(r) == "outer::client::notify") {
                EXPECT_EQ(node, 0U) << "one definition";
                node = snap.model().node_id(r);
            }
        }
        EXPECT_NE(node, 0U);
        return std::pair{node, held};
    };
    const auto expect_fresh = [&](const indexer::IndexSnapshot& snap) {
        const auto [e, s] = fresh();
        EXPECT_EQ(edges(snap), e);
        EXPECT_EQ(symbols(snap), s);
    };
    std::uint64_t method = 0;
    {
        auto o = options();
        o.watcher = [](const fs::path& root) { return watch::make_native_watcher(root); };
        auto index = open(std::move(o));
        auto report = index->settle();
        const auto function = notify(*report.snapshot).first;
        expect_fresh(*report.snapshot);
        spit(repo() / "native/client.hpp", cls);
        report = index->settle();
        EXPECT_EQ(report.changed, 1U);
        const auto [now, held] = notify(*report.snapshot, function);
        EXPECT_NE(now, function) << "a retagged node is a new one";
        EXPECT_FALSE(held);
        expect_fresh(*report.snapshot);
        method = now;
        ASSERT_TRUE(index->checkpoint().has_value());
    }
    spit(repo() / "rows/other.py", "def other(): pass\n"); // any change restores the graph
    {
        auto warm = open();
        const auto report = warm->settle();
        EXPECT_TRUE(report.apply.restored);
        EXPECT_TRUE(report.apply.problems.empty()) << report.apply.problems.front().what;
        EXPECT_EQ(notify(*report.snapshot).first, method);
        expect_fresh(*report.snapshot);
        ASSERT_TRUE(warm->checkpoint().has_value());
    }
    spit(repo() / "native/client.hpp", space); // edited while nothing ran
    auto again = open();
    const auto report = again->settle();
    EXPECT_TRUE(report.apply.restored);
    EXPECT_TRUE(report.apply.problems.empty()) << report.apply.problems.front().what;
    const auto [now, held] = notify(*report.snapshot, method);
    EXPECT_NE(now, method);
    EXPECT_FALSE(held);
    expect_fresh(*report.snapshot);
}

// Which language a `.h` is depends on its text, so a save can change it: the
// facts of the other language are not reused, by a running index or a warm one.
class HeaderLanguageTest : public IncrementalTest {
protected:
    HeaderLanguageTest() {
        spit(header(), c_text);
        spit(repo() / "native/shape.cpp",
             "#include \"shape.h\"\nint Box::area() const { return sides(3); }\n");
    }

    fs::path header() const { return repo() / "native/shape.h"; }

    static std::string language(const indexer::IndexSnapshot& snap,
                                std::string_view path = "native/shape.h") {
        const auto file = snap.file_index(path);
        return file ? snap.files()[*file]->extracted->summary().language : "<none>";
    }

    void expect_fresh(const indexer::IndexSnapshot& snap, const std::string& language_id) {
        EXPECT_EQ(language(snap), language_id);
        const auto [e, s] = fresh();
        EXPECT_EQ(edges(snap), e);
        EXPECT_EQ(symbols(snap), s);
    }

    const std::string c_text = "int sides(int n);\n";
    const std::string cpp_text = c_text + "class Box {\n  int area() const;\n};\n";
};

TEST_F(HeaderLanguageTest, ASaveThatChangesItMatchesAFreshIndex) {
    auto o = options();
    o.watcher = [](const fs::path& root) { return watch::make_native_watcher(root); };
    auto index = open(std::move(o));
    expect_fresh(*index->settle().snapshot, "c");
    for (const auto& [text, language] : {std::pair{cpp_text, "cpp"},
                                         {c_text, "c"},
                                         {cpp_text + "// twice\n", "cpp"},
                                         {cpp_text, "cpp"},
                                         {"/* " + cpp_text + " */\n" + c_text, "c"}}) {
        spit(header(), text);
        const auto report = index->settle();
        EXPECT_EQ(report.changed, 1U) << text;
        expect_fresh(*report.snapshot, language);
    }
}

TEST_F(HeaderLanguageTest, AWarmStartAfterTheEditMatchesAFreshIndex) {
    checkpoint_cold();
    for (const auto& [text, language] : {std::pair{cpp_text, "cpp"}, {c_text, "c"}}) {
        spit(header(), text);
        auto warm = open();
        expect_fresh(*warm->settle().snapshot, language);
        ASSERT_TRUE(warm->checkpoint().has_value());
    }
}

TEST_F(HeaderLanguageTest, OneTextUnderTwoNamesIsCachedPerLanguage) {
    spit(repo() / "native/shape.hpp", c_text); // C++ by name, C by text alone
    auto index = open();
    const auto report = index->settle();
    EXPECT_EQ(language(*report.snapshot), "c");
    EXPECT_EQ(language(*report.snapshot, "native/shape.hpp"), "cpp");
}

// Named from the bytes it is read from: a header that was away when its language was
// asked, and is back for the parse, is not C because of what nobody read.
TEST_F(HeaderLanguageTest, OneThatComesBackMidJobIsNotNamedFromNothing) {
    fs::remove(header());
    core::BackgroundPool pool(1);
    indexer::ExtractCounters counters;
    std::vector<indexer::ExtractRequest> requests(1);
    requests[0].path = "native/shape.h";
    const auto back = [&](const analysis::extract::FactsKey&) {
        spit(header(), cpp_text); // the lookup runs between the two
        return std::shared_ptr<const indexer::Extracted>{};
    };
    const auto out =
        indexer::run_extract_jobs(repo(), requests, analysis::parse::LanguageRegistry::builtin(),
                                  back, pool, counters, nullptr);
    ASSERT_EQ(out.size(), 1U);
    EXPECT_EQ(out[0].kind, indexer::ExtractOutcome::Kind::vanished);
    EXPECT_FALSE(out[0].problem.empty());
    EXPECT_EQ(counters.parsed.load(), 0U);
}

// A plugin is loaded when its language's first file is extracted. One that does not
// load is no fault of that file: recorded as one, it would be cached as a file
// without symbols.
TEST_F(HeaderLanguageTest, APluginThatDoesNotLoadFailsTheJobNotTheFile) {
    static std::atomic<int> loads{0};
    loads = 0;
    const auto registry = analysis::parse::LanguageRegistry::official(
        [](const analysis::OfficialRow& row) -> const analysis::OfficialLanguage& {
            ++loads;
            (void)plugin::load_plugin(
                "plugins/" + std::string(row.dir),
                [](std::string_view) { return std::optional<std::string>("return { name = 1 }"); },
                {});
            return analysis::official_language(row);
        });
    core::BackgroundPool pool(1);
    indexer::ExtractCounters counters;
    std::vector<indexer::ExtractRequest> requests(1);
    requests[0].path = "native/shape.h";
    const auto nothing_cached = [](const analysis::extract::FactsKey&) {
        return std::shared_ptr<const indexer::Extracted>{};
    };
    EXPECT_THROW(indexer::run_extract_jobs(repo(), requests, registry, nothing_cached, pool,
                                           counters, nullptr),
                 core::PluginError);
    EXPECT_EQ(loads.load(), 1) << "the job failed before it asked for the plugin";
    EXPECT_EQ(counters.failed.load(), 0U) << "recorded as a failure of the file";
    EXPECT_EQ(counters.parsed.load(), 0U);
}

TEST_F(HeaderLanguageTest, AnOverrideWinsOverTheText) {
    spit(repo() / "ulsp.toml", "[languages]\n\"*.h\" = \"c\"\n");
    spit(header(), cpp_text);
    EXPECT_EQ(language(*open()->settle().snapshot), "c");
}

} // namespace
} // namespace ulsp::test
