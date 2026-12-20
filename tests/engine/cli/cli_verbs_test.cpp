// The batch verbs end to end, in-process: goldens for the answers, the
// --json envelope's shape, and the exit-code table (0 ok, 1 verdict false,
// 2 usage, 3 index unusable, 4 internal).
#include "../core/umask.hpp"
#include "cli_fixture.hpp"
#include "engine/core/path_encoding.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>

namespace ulsp::test {
namespace {

using cli::Exit;

class CliVerbs : public CliFixture {
protected:
    void SetUp() override { ASSERT_EQ(run({"init"}).exit, Exit::ok); }
};

TEST_F(CliVerbs, InitIndexesAndPrintsASummary) {
    const auto r = run({"init", "--json"});
    EXPECT_EQ(r.exit, Exit::ok);
    const auto doc = r.json();
    const auto root = doc.root();
    EXPECT_EQ(root.require("status").as_string(), "ok");
    EXPECT_NE(root.require("summary").as_string().find("indexed 10 files"), std::string::npos);
    EXPECT_EQ(root.require("data").require("changed").as_int(), 0); // init over a fresh index
    EXPECT_EQ(root.require("data").require("index").require("pending_files").as_int(), 0);
    EXPECT_TRUE(root.require("next").is_array());
}

TEST_F(CliVerbs, SearchSymbolRelationsImpactGoldens) {
    const auto search = run({"search", "parse", "config"});
    EXPECT_EQ(search.exit, Exit::ok);
    expect_golden("search.txt", search.out);

    const auto symbol = run({"symbol", "parseConfig"});
    EXPECT_EQ(symbol.exit, Exit::ok);
    expect_golden("symbol.txt", symbol.out);

    const auto relations = run({"relations", "src/config.ts:parseConfig"});
    EXPECT_EQ(relations.exit, Exit::ok);
    expect_golden("relations.txt", relations.out);

    const auto impact = run({"impact", "open_store"});
    EXPECT_EQ(impact.exit, Exit::ok);
    expect_golden("impact.txt", impact.out);
}

TEST_F(CliVerbs, ImpactFromADiffNamesTheAffectedTests) {
    const std::string diff = "diff --git a/src/config.ts b/src/config.ts\n"
                             "--- a/src/config.ts\n+++ b/src/config.ts\n"
                             "@@ -2,1 +2,1 @@\n-x\n+y\n";
    const auto impact = run({"impact", "--diff", "-"}, diff);
    EXPECT_EQ(impact.exit, Exit::ok);
    expect_golden("impact_diff.txt", impact.out);

    const auto affected = run({"affected", "--diff", "-"}, diff);
    EXPECT_EQ(affected.exit, Exit::ok);
    EXPECT_EQ(affected.out, "test/config.test.ts\n");

    const auto by_file = run({"affected", "pkg/store.py"});
    EXPECT_EQ(by_file.out, "tests/test_service.py\n");
    const auto by_stdin = run({"affected", "--stdin"}, "pkg/store.py\r\n");
    EXPECT_EQ(by_stdin.out, "tests/test_service.py\n");
}

TEST_F(CliVerbs, AffectedKeepsTheChangedPathWhenItNowNamesASymlink) {
    const auto changed = repo() / "src/config.ts";
    ASSERT_TRUE(fs::remove(changed));
    std::error_code error;
    fs::create_symlink("log.ts", changed, error);
#ifdef _WIN32
    if (error == std::errc::permission_denied || error.value() == 1314) {
        GTEST_SKIP() << "Creating a Windows symlink requires Developer Mode or elevation";
    }
#endif
    ASSERT_FALSE(error) << error.message();
    const auto expect_config_test = [&](const auto& path, const auto& cwd) {
        const auto result = run({"affected", path}, {}, cwd);
        EXPECT_EQ(result.exit, Exit::ok) << result.err;
        EXPECT_TRUE(result.out.starts_with("test/config.test.ts\n")) << result.out;
    };
    expect_config_test("src/config.ts", repo());
    expect_config_test(changed.string(), repo());

    const auto alias = scratch_.path() / "alias";
    fs::create_directory_symlink(repo(), alias, error);
    ASSERT_FALSE(error) << error.message();
    expect_config_test("src/config.ts", alias);
    expect_config_test((alias / "src/config.ts").string(), repo());
}

TEST_F(CliVerbs, AffectedDoesNotFollowAnOutsideSymlinkIntoTheCheckout) {
    const auto outside = scratch_.path() / "external-config.ts";
    std::error_code error;
    fs::create_symlink(repo() / "src/config.ts", outside, error);
#ifdef _WIN32
    if (error == std::errc::permission_denied || error.value() == 1314) {
        GTEST_SKIP() << "Creating a Windows symlink requires Developer Mode or elevation";
    }
#endif
    ASSERT_FALSE(error) << error.message();
    const auto result = run({"affected", "--json", outside.string()});
    EXPECT_EQ(result.exit, Exit::ok) << result.err;
    EXPECT_EQ(result.out.find("test/config.test.ts"), std::string::npos) << result.out;
    // The checkout root is canonical, but the supplied outside path may use a
    // Windows short-name alias for a parent directory.
    const auto lexical = outside.lexically_normal().lexically_relative(fs::canonical(repo()));
    ASSERT_FALSE(lexical.empty());
    EXPECT_NE(result.out.find("\"not_indexed\":[\"" + lexical.generic_string() + "\"]"),
              std::string::npos)
        << result.out;
}

#ifndef _WIN32
TEST_F(CliVerbs, AffectedStdinPrefersAnIndexedPathEndingInCarriageReturn) {
    spit(repo() / "ulsp.toml", "[languages]\n\"src/trailing.ts*\" = \"typescript\"\n");
    spit(repo() / "src/trailing.ts\r", "export const trailing = 1;\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto result = run({"affected", "--json", "--stdin"}, "src/trailing.ts\r\n");
    EXPECT_EQ(result.exit, Exit::ok) << result.err;
    EXPECT_NE(result.out.find("\"not_indexed\":[]"), std::string::npos) << result.out;
}
#endif

#ifndef _WIN32
TEST_F(CliVerbs, BlameUsesTheFilesystemParentOfTheSuppliedPath) {
    constexpr auto source = "def probe():\n    return 1\n";
    spit(repo() / "leaf.py", source);
    spit(repo() / "other/leaf.py", source);
    fs::create_directory(repo() / "other/nested");
    fs::create_directory_symlink("other/nested", repo() / "link");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);

    const auto blame = run({"ingest-blame", "link/../leaf.py"},
                           "3333333333333333333333333333333333333333 1 1 1\nauthor Ann\n"
                           "author-time 1765152000\n\tdef probe():\n");
    ASSERT_EQ(blame.exit, Exit::ok) << blame.err;
    const auto nested = run({"symbol", "other/leaf.py:probe"});
    EXPECT_EQ(nested.exit, Exit::ok) << nested.err;
    EXPECT_NE(nested.out.find("by Ann"), std::string::npos) << nested.out;
    const auto root = run({"symbol", "leaf.py:probe"});
    EXPECT_EQ(root.exit, Exit::ok) << root.err;
    EXPECT_EQ(root.out.find("by Ann"), std::string::npos) << root.out;
}
#endif

TEST_F(CliVerbs, CochangeAcceptsAUnicodeGitWorkspacePrefix) {
    fs::create_directory(repo() / ".git");
    const auto workspace = repo() / fs::path(u8"caf\u00e9");
    spit(workspace / "first.ts", "export const first = 1;\n");
    spit(workspace / "second.ts", "export const second = 2;\n");
    const auto initialized = run({"init"}, {}, workspace);
    ASSERT_EQ(initialized.exit, Exit::ok) << initialized.err;

    constexpr char log[] = "\0aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n\n"
                           "\"caf\\303\\251/first.ts\"\n"
                           "\"caf\\303\\251/second.ts\"\n";
    const auto result = run({"ingest-cochange"}, std::string(log, sizeof(log) - 1), workspace);
    ASSERT_EQ(result.exit, Exit::ok) << result.err;
    EXPECT_NE(result.out.find("1 file pairs"), std::string::npos) << result.out;
}

TEST_F(CliVerbs, ExportsReportUnicodePathsFromTheWorkingDirectory) {
    // An export refuses a directory that a shared group may write, which the
    // umask of the machine would make of `cwd`.
    const UmaskScope not_shared(0022);
    const auto cwd = scratch_.path() / fs::path(u8"output-\u4e00");
    fs::create_directory(cwd);
    const auto root = repo().string();
    const auto graph = run({"export", "--jsonl", "--json", "--root", root, "graph.jsonl"}, {}, cwd);
    ASSERT_EQ(graph.exit, Exit::ok) << graph.err;
    const auto graph_path = cwd / "graph.jsonl";
    const auto graph_json = graph.json();
    EXPECT_EQ(graph_json.root().require("data").require("path").as_string(),
              core::path_to_utf8(graph_path));
    EXPECT_TRUE(
        graph_json.root().require("summary").as_string().ends_with(core::path_to_utf8(graph_path)));
    EXPECT_TRUE(fs::is_regular_file(graph_path));

    const auto sqlite = run({"export", "--sqlite", "--json", "--root", root, "graph.db"}, {}, cwd);
    ASSERT_EQ(sqlite.exit, Exit::ok) << sqlite.err;
    const auto database = cwd / "graph.db";
    const auto sqlite_json = sqlite.json();
    EXPECT_TRUE(
        sqlite_json.root().require("summary").as_string().ends_with(core::path_to_utf8(database)));
    EXPECT_TRUE(fs::is_regular_file(database));
}

TEST_F(CliVerbs, ExportWithJsonRequiresANamedDestination) {
    for (const std::string_view format : {"--jsonl", "--graphml", "--scip"}) {
        const auto rejected = run({"export", format, "--json", "-"});
        ASSERT_EQ(rejected.exit, Exit::usage) << format << rejected.err;
        ASSERT_TRUE(rejected.out.starts_with('{') && rejected.out.ends_with('\n'));
        EXPECT_EQ(rejected.out.find('\n'), rejected.out.size() - 1);
        const auto error = rejected.json();
        EXPECT_EQ(error.root().require("status").as_string(), "usage");

        const auto raw = run({"export", format, "-"});
        ASSERT_EQ(raw.exit, Exit::ok) << format << raw.err;
        ASSERT_FALSE(raw.out.empty());
        const auto file = scratch_.path() / ("graph." + std::string(format.substr(2)));
        const auto path = file.string();
        const auto named = run({"export", format, "--json", path});
        ASSERT_EQ(named.exit, Exit::ok) << format << named.err;
        const auto envelope = named.json();
        EXPECT_EQ(envelope.root().require("status").as_string(), "ok");
        EXPECT_EQ(raw.out, slurp(file)) << format;
    }
    const auto unindexed = scratch_.path().string();
    EXPECT_EQ(run({"export", "--jsonl", "--json", "--root", unindexed, "-"}).exit, Exit::usage);
}

TEST_F(CliVerbs, SyncAfterAnEditPrintsTheChangedCountAndUpdatesAnswers) {
    EXPECT_EQ(run({"sync"}).out, "changed 0 files\n");
    spit(repo() / "pkg/store.py", slurp(repo() / "pkg/store.py") + "\n\ndef close_store():\n"
                                                                   "    return None\n");
    spit(repo() / "go/more.go", "package main\n\nfunc more() {}\n");
    const auto pending = run({"symbol", "close_store"});
    EXPECT_EQ(pending.exit, Exit::verdict_false); // not integrated yet...
    EXPECT_NE(pending.out.find("2 files changed on disk"), std::string::npos); // ...and says so
    EXPECT_EQ(run({"sync"}).out, "changed 2 files\n");
    EXPECT_EQ(run({"symbol", "close_store"}).exit, Exit::ok);
    EXPECT_EQ(run({"sync"}).out, "changed 0 files\n");
}

// ADR 0010 (#152): guessed edges are counted, followed only on request.
TEST_F(CliVerbs, ImpactAndRelationsFollowGuessesOnlyWithAllowHeuristic) {
    spit(repo() / "pkg/guesses.py", "class Alpha:\n    def fetch(self):\n        return 1\n\n\n"
                                    "class Beta:\n    def fetch(self):\n        return 2\n\n\n"
                                    "def guess(x):\n    return x.fetch()\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);

    const auto impact = run({"impact", "Alpha.fetch"});
    EXPECT_NE(impact.out.find("0 dependents in 1 files, 0 tests, +1 uncertain dependents"),
              std::string::npos)
        << impact.out;
    const auto wide = run({"impact", "Alpha.fetch", "--allow-heuristic", "--json"});
    ASSERT_EQ(wide.exit, Exit::ok);
    const auto wide_doc = wide.json();
    const auto dependents = wide_doc.root().require("data").require("dependents").elements();
    ASSERT_EQ(dependents.size(), 1U);
    EXPECT_EQ(dependents[0].require("name").as_string(), "guess");
    EXPECT_TRUE(dependents[0].require("heuristic").as_bool());

    const auto rel = run({"relations", "Alpha.fetch", "--json"}).json();
    EXPECT_EQ(rel.root().require("data").require("incoming").elements().size(), 0U);
    EXPECT_EQ(rel.root().require("data").require("uncertain_incoming").as_uint32(), 1U);
    const auto all = run({"relations", "Alpha.fetch", "--allow-heuristic", "--json"}).json();
    EXPECT_EQ(all.root().require("data").require("incoming").elements().size(), 1U);
}

TEST_F(CliVerbs, RelationsJsonSeparatesCallsFromOtherRelations) {
    const auto doc = run({"relations", "src/config.ts:parseConfig", "--json"}).json();
    const auto data = doc.root().require("data");
    EXPECT_EQ(data.require("incoming").elements().size(), 2U);
    EXPECT_EQ(data.require("callers").elements().size(), 2U);
    // calls defaults, references Config, reads Config.verbose
    EXPECT_EQ(data.require("outgoing").elements().size(), 3U);
    const auto callees = data.require("callees").elements();
    ASSERT_EQ(callees.size(), 1U);
    EXPECT_EQ(callees[0].require("name").as_string(), "defaults");

    const auto config = run({"relations", "src/config.ts:Config", "--json"}).json();
    EXPECT_TRUE(config.root().require("data").require("callers").elements().empty());
    EXPECT_FALSE(config.root().require("data").require("incoming").elements().empty());
}

TEST_F(CliVerbs, PathAndCycles) {
    const auto path = run({"path", "main", "defaults"});
    EXPECT_EQ(path.exit, Exit::ok);
    expect_golden("path.txt", path.out);
    EXPECT_EQ(run({"path", "defaults", "main"}).exit, Exit::verdict_false);

    const auto cycles = run({"cycles"});
    EXPECT_EQ(cycles.exit, Exit::verdict_false); // src/main.ts <-> src/log.ts
    EXPECT_EQ(cycles.out, "1 import cycles\n  cycle: src/log.ts src/main.ts\n");
    spit(repo() / "src/log.ts", "export function log(message: string): void {}\n");
    run({"sync"});
    EXPECT_EQ(run({"cycles"}).exit, Exit::ok);
}

TEST_F(CliVerbs, PathWithKIsTheMcpAnswer) {
    spit(repo() / "pkg/kpaths.py", "def kp_target():\n    return 1\n\n\n"
                                   "def kp_short():\n    return kp_target()\n\n\n"
                                   "def kp_long():\n    return kp_short()\n\n\n"
                                   "def kp_top():\n    kp_short()\n    return kp_long()\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto two = run({"path", "kp_top", "kp_target", "--k", "3"});
    EXPECT_EQ(two.exit, Exit::ok) << two.err;
    EXPECT_NE(two.out.find("2 paths from kp_top to kp_target (2, 3 hops); "
                           "no other path within 6 hops"),
              std::string::npos)
        << two.out;
    EXPECT_NE(two.out.find("path 1: 2 hops\n"), std::string::npos) << two.out;
    EXPECT_NE(two.out.find("path 2: 3 hops\n"), std::string::npos) << two.out;
    const auto json = run({"path", "kp_top", "kp_target", "--k", "3", "--json"}).json();
    EXPECT_EQ(json.root().require("data").require("text").as_string(), two.out);

    EXPECT_EQ(run({"path", "kp_target", "kp_top", "--k", "3"}).exit, Exit::verdict_false);
    EXPECT_EQ(run({"path", "no_such_symbol", "kp_top", "--k", "3"}).exit, Exit::verdict_false);
    const auto refused = run({"path", "kp_top", "kp_target", "--k", "6"});
    EXPECT_EQ(refused.exit, Exit::usage);
    EXPECT_NE(refused.err.find("--k is at most 5, got 6"), std::string::npos) << refused.err;
    EXPECT_EQ(run({"path", "kp_top", "kp_target", "--k", "0"}).exit, Exit::usage);
}

/// A day passes between any two readings.
class DayPerReading final : public core::Clock {
public:
    std::chrono::steady_clock::time_point now() const noexcept override {
        return std::chrono::steady_clock::time_point{std::chrono::hours(24) * ++readings_};
    }

    std::chrono::system_clock::time_point wall_now() const noexcept override {
        return std::chrono::system_clock::now();
    }

private:
    mutable std::atomic<int> readings_ = 0;
};

// Out of time with no route: neither "there is one" nor "there is none".
TEST_F(CliVerbs, APathSearchCutShortIsNoVerdict) {
    const DayPerReading clock;
    std::istringstream in;
    std::ostringstream out;
    std::ostringstream err;
    const cli::CliEnv env{repo(), cache_env(), in, out, err, clock};
    const std::vector<std::string_view> args{"path", "defaults", "main", "--k", "3"};
    EXPECT_EQ(cli::run(args, env), Exit::internal) << out.str();
    EXPECT_NE(err.str().find("was found or ruled out"), std::string::npos) << err.str();
}

TEST_F(CliVerbs, StatusStrictIsTheFreshnessVerdict) {
    EXPECT_EQ(run({"status", "--strict"}).exit, Exit::ok);
    spit(repo() / "go/more.go", "package main\n");
    const auto stale = run({"status", "--strict", "--json"});
    EXPECT_EQ(stale.exit, Exit::verdict_false);
    EXPECT_EQ(stale.json().root().require("status").as_string(), "false");
    EXPECT_EQ(run({"status"}).exit, Exit::ok); // not strict: stale is still usable
}

TEST_F(CliVerbs, StatusJsonCountsEdgesLanguagesAndProblemFiles) {
    spit(repo() / "pkg/broken.py", "def broken(:\n    return 1\n");
    run({"sync"});
    const auto doc = run({"status", "--json"}).json();
    const auto index = doc.root().require("data").require("index");
    EXPECT_EQ(index.require("files").as_int(), 11);
    EXPECT_GT(index.require("symbols").as_int(), 0);
    EXPECT_GT(index.require("edges").as_int(), 0);
    EXPECT_EQ(index.require("parse_errors").as_int(), 1);
    EXPECT_EQ(index.require("unparsed").as_int(), 0);
    EXPECT_EQ(index.require("failed").as_int(), 0);
    EXPECT_TRUE(index.require("failures").elements().empty());
    const auto python = index.require("languages").require("python");
    EXPECT_EQ(python.require("level").as_string(), "T2");
    EXPECT_EQ(python.require("files").as_int(), 5);
    EXPECT_GT(python.require("symbols").as_int(), 0);
    EXPECT_EQ(python.require("parse_errors").as_int(), 1);
    EXPECT_EQ(python.require("unparsed").as_int(), 0);
    EXPECT_EQ(python.require("failed").as_int(), 0);
}

TEST_F(CliVerbs, ExitCodeTable) {
    struct Case {
        std::vector<std::string_view> args;
        Exit exit;
    };

    const std::vector<Case> cases{
        {{"status"}, Exit::ok},
        {{"symbol", "parseConfig"}, Exit::ok},
        {{"symbol", "noSuchThing"}, Exit::verdict_false},
        {{"cycles"}, Exit::verdict_false},
        {{"frobnicate"}, Exit::usage},
        {{"symbol"}, Exit::usage},
        {{"search", "x", "--limit", "zero"}, Exit::usage},
        {{"search", "x", "--bogus"}, Exit::usage},
        {{"index"}, Exit::usage},
        {{"impact"}, Exit::usage},
        {{"init", "/definitely/not/a/dir"}, Exit::usage},
        {{"index", "--rebuild"}, Exit::ok},
    };
    for (const auto& c : cases) {
        const auto r = run(c.args);
        EXPECT_EQ(r.exit, c.exit) << c.args.front() << ": " << r.out << r.err;
    }
    const fs::path empty = scratch_.path() / "empty";
    fs::create_directories(empty);
    EXPECT_EQ(run({"status"}, {}, empty).exit, Exit::unusable);
    EXPECT_EQ(run({"search", "x"}, {}, empty).exit, Exit::unusable);
}

TEST_F(CliVerbs, JsonEnvelopeOnEveryOutcome) {
    for (const auto& args :
         std::vector<std::vector<std::string_view>>{{"search", "serve", "--json"},
                                                    {"symbol", "nope", "--json"},
                                                    {"frobnicate", "--json"},
                                                    {"relations", "serve", "--json"},
                                                    {"doctor", "--json"}}) {
        const auto r = run(args);
        const auto doc = r.json();
        const auto root = doc.root();
        EXPECT_TRUE(root.require("status").is_string()) << r.out;
        EXPECT_TRUE(root.require("summary").is_string());
        EXPECT_TRUE(root.require("data").is_object());
        EXPECT_TRUE(root.require("next").is_array());
    }
}

TEST_F(CliVerbs, HandlesNameOneSymbol) {
    const auto doc = run({"search", "open_store", "--json"}).json();
    const auto hits = doc.root().require("data").require("hits").elements();
    ASSERT_FALSE(hits.empty());
    const std::string handle(hits.front().require("handle").as_string());
    const auto by_handle = run({"symbol", handle, "--json"}).json();
    const auto symbols = by_handle.root().require("data").require("symbols").elements();
    ASSERT_EQ(symbols.size(), 1U);
    EXPECT_EQ(symbols.front().require("name").as_string(), "open_store");
}

// #161: a C++ name spelled with its own `::` qualifier names the symbol.
TEST_F(CliVerbs, ImpactTakesACppQualifiedName) {
    spit(repo() / "native/plugin.hpp", "namespace ulsp::plugin {\nstruct Plugin {\n    int id = "
                                       "0;\n};\n} // namespace ulsp::plugin\n");
    spit(repo() / "native/load.cpp",
         "#include \"plugin.hpp\"\n\n"
         "int load(const ulsp::plugin::Plugin& p) {\n    return p.id;\n}\n");
    ASSERT_EQ(run({"init"}).exit, Exit::ok);
    const auto r = run({"impact", "ulsp::plugin::Plugin"});
    EXPECT_EQ(r.exit, Exit::ok) << r.out << r.err;
    EXPECT_NE(r.out.find("native/load.cpp"), std::string::npos) << r.out;
}

// #136: `symbol app::Store` must name the exact symbol a `search Store` hit
// describes, even when another namespace declares the same class name.
TEST_F(CliVerbs, SymbolTakesTheCppQualifiedNameOfASearchHit) {
    spit(repo() / "native/stores.cpp",
         "namespace app {\nclass Store {};\n} // namespace app\n"
         "namespace other {\nclass Store {};\n} // namespace other\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok) << "cpp fixture not indexed";

    const auto search = run({"search", "Store", "--limit", "50", "--json"});
    ASSERT_EQ(search.exit, Exit::ok) << search.out << search.err;
    const auto search_doc = search.json();
    const auto hits = search_doc.root().require("data").require("hits").elements();
    const auto it = std::find_if(hits.begin(), hits.end(), [](const auto& hit) {
        return hit.require("name").as_string() == "app::Store";
    });
    ASSERT_NE(it, hits.end()) << search.out;
    const std::string handle(it->require("handle").as_string());
    const std::string path(it->require("path").as_string());
    ASSERT_FALSE(handle.empty()) << search.out;
    EXPECT_EQ(path, "native/stores.cpp") << search.out;

    const auto symbol = run({"symbol", "app::Store", "--json"});
    ASSERT_EQ(symbol.exit, Exit::ok) << symbol.out << symbol.err;
    EXPECT_EQ(symbol.out.find("no symbol matches"), std::string::npos) << symbol.out;
    const auto symbol_doc = symbol.json();
    const auto symbols = symbol_doc.root().require("data").require("symbols").elements();
    ASSERT_EQ(symbols.size(), 1U) << symbol.out;
    EXPECT_EQ(symbols.front().require("handle").as_string(), handle);
    EXPECT_EQ(symbols.front().require("path").as_string(), path);
    EXPECT_EQ(symbols.front().require("name").as_string(), "app::Store");

    // A dotted qualified lookup must still select the same symbol.
    const auto dotted = run({"symbol", "app.Store", "--json"});
    ASSERT_EQ(dotted.exit, Exit::ok) << dotted.out << dotted.err;
    const auto dotted_doc = dotted.json();
    const auto dotted_symbols = dotted_doc.root().require("data").require("symbols").elements();
    ASSERT_EQ(dotted_symbols.size(), 1U) << dotted.out;
    EXPECT_EQ(dotted_symbols.front().require("handle").as_string(), handle);
}

TEST_F(CliVerbs, DoctorReportsOneRowPerCheck) {
    const auto r = run({"doctor"});
    EXPECT_NE(r.out.find("ok    engine: ulsp "), std::string::npos) << r.out;
    EXPECT_NE(r.out.find("cache dir: " + cache_dir().string()), std::string::npos);
    EXPECT_NE(r.out.find("language python: grammar ABI"), std::string::npos);
}

} // namespace
} // namespace ulsp::test
