// The batch verbs end to end, in-process: goldens for the answers, the
// --json envelope's shape, and the exit-code table (0 ok, 1 verdict false,
// 2 usage, 3 index unusable, 4 internal).
#include "../core/umask.hpp"
#include "cli/verbs.hpp"
#include "cli_fixture.hpp"
#include "engine/core/path_encoding.hpp"

#include <algorithm>
#include <set>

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

    // The change reaches `main`, which any test may start: each of them is listed.
    const auto affected = run({"affected", "--diff", "-"}, diff);
    EXPECT_EQ(affected.exit, Exit::ok);
    EXPECT_EQ(affected.out, "test/config.test.ts\ntests/test_service.py\n");

    const auto by_file = run({"affected", "pkg/store.py"});
    EXPECT_EQ(by_file.out, "tests/test_service.py\n");
    const auto by_stdin = run({"affected", "--stdin"}, "pkg/store.py\r\n");
    EXPECT_EQ(by_stdin.out, "tests/test_service.py\n");
}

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
    EXPECT_NE(impact.out.find("0 dependents in 1 file, 0 tests, +1 uncertain dependent"),
              std::string::npos)
        << impact.out;
    // Beside a zero they are listed, marked: only counted, they were read as "nobody".
    const std::string guess = "uncertain (1, none proven):\n"
                              "- calls_candidate function guess (pkg/guesses.py:11)";
    for (const std::string verb : {"impact", "relations", "symbol"}) {
        const auto zero = run({verb, "Alpha.fetch"}).out;
        EXPECT_NE(zero.find(guess), std::string::npos) << verb << ": " << zero;
    }
    const auto listed = run({"relations", "Alpha.fetch", "--allow-heuristic"}).out;
    EXPECT_EQ(listed.find("none proven"), std::string::npos) << "listed twice: " << listed;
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
    const auto zero = rel.root().require("data").require("unexplained_uses").elements();
    ASSERT_EQ(zero.size(), 1U);
    EXPECT_EQ(zero[0].require("total_guesses").as_uint32(), 1U);
    const auto guesses = zero[0].require("guesses").elements();
    ASSERT_EQ(guesses.size(), 1U);
    EXPECT_EQ(guesses[0].require("name").as_string(), "guess");
    EXPECT_EQ(guesses[0].require("candidates").as_uint32(), 2U);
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
    const auto path = run({"path", "src/main.ts:main", "defaults"});
    EXPECT_EQ(path.exit, Exit::ok);
    expect_golden("path.txt", path.out);
    EXPECT_EQ(run({"path", "defaults", "src/main.ts:main"}).exit, Exit::verdict_false);

    const auto cycles = run({"cycles"});
    EXPECT_EQ(cycles.exit, Exit::verdict_false); // src/main.ts <-> src/log.ts
    EXPECT_EQ(cycles.out, "1 import cycles\n  cycle: src/log.ts src/main.ts\n");
    spit(repo() / "src/log.ts", "export function log(message: string): void {}\n");
    run({"sync"});
    EXPECT_EQ(run({"cycles"}).exit, Exit::ok);
}

// A cut answer says out of how many, in text and in `total`.
TEST_F(CliVerbs, ALimitCutsTheListAndNeverTheCount) {
    std::string source = "def target():\n    return 1\n";
    for (const char c : {'a', 'b', 'c', 'd'}) {
        source += std::string("\n\ndef user_") + c + "():\n    return target()\n";
    }
    spit(repo() / "pkg/many.py", source);
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto listed = [&](std::vector<std::string_view> args, std::string_view list,
                            std::string_view total) {
        args.insert(args.end(), {"--limit", "2", "--json"});
        const auto data = run(args).json().root().require("data");
        EXPECT_TRUE(data.require("truncated").as_bool()) << args.front();
        EXPECT_EQ(data.require(list).elements().size(), 2U) << args.front();
        return data.require(total).as_int();
    };
    EXPECT_GE(listed({"search", "user"}, "hits", "total"), 4);
    EXPECT_EQ(listed({"relations", "target"}, "incoming", "total_incoming"), 4);
    EXPECT_EQ(listed({"impact", "target"}, "dependents", "total"), 4);
    const auto impact = run({"impact", "target", "--limit", "2"});
    EXPECT_NE(impact.out.find("4 dependents"), std::string::npos) << impact.out;
    EXPECT_NE(impact.out.find("the first 2 listed"), std::string::npos) << impact.out;
    const auto relations = run({"relations", "target", "--limit", "2"});
    EXPECT_NE(relations.out.find("2 of 4"), std::string::npos) << relations.out;
    const auto all = run({"relations", "target", "--json"}).json().root().require("data");
    EXPECT_FALSE(all.require("truncated").as_bool());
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
    EXPECT_EQ(python.require("tier").as_string(), "semantics");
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
        {{"affected", "pkg/store.py"}, Exit::ok},
        {{"affected", "no/such/file.ts"}, Exit::ok}, // every test
        {{"affected", "no/such/file.ts", "--limit", "1"}, Exit::verdict_false},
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

// Whoever reads why the server did not start may have met ulsp in a repository's .mcp.json.
TEST_F(CliVerbs, AServerThatCannotStartSaysWhatItIsAndWhatNamesTheFix) {
    const auto serve = [this](std::vector<std::string_view> args, const cli::Outside& outside) {
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;
        const auto exit =
            cli::run(args, {repo(), cache_env(), in, out, err, clock_, outside, {home(), {}}});
        EXPECT_NE(exit, Exit::ok);
        EXPECT_EQ(out.str(), "") << "a client reads the protocol there";
        return err.str();
    };
    const std::string_view introduction =
        "\nulsp is the code index that agents and editors ask "
        "(https://github.com/developerz-ai/universal-lsp); `ulsp doctor` names what ";
    cli::Outside outside;
    outside.handlers.emplace("serve", [](const auto&, auto&) -> cli::Answer {
        throw core::ConfigError("the test", "ULSP_MAX_THREADS is \"many\"", "set it to a number");
    });
    const auto refused = serve({"serve", "--mcp"}, outside);
    EXPECT_TRUE(refused.starts_with("ulsp: ULSP_MAX_THREADS is \"many\" (set it to a number)\n"))
        << refused;
    EXPECT_NE(refused.find(introduction), std::string::npos) << refused;
    // A session that ended badly had started, and a wrong command line has its usage.
    outside.handlers["serve"] = [](const auto&, auto&) {
        cli::Answer ended;
        ended.raw = true;
        ended.exit = Exit::internal;
        return ended;
    };
    EXPECT_EQ(serve({"serve", "--mcp"}, outside), "");
    EXPECT_EQ(serve({"serve", "--mpc"}, outside).find(introduction), std::string::npos);
}

// A command in the table that nothing runs would parse, have its help, and then fail.
TEST(EngineCliTable, EveryCommandHasSomethingThatRunsIt) {
    const std::set<std::string_view> outside{"serve",     "daemon", "service", "install",
                                             "uninstall", "plugin", "update"};
    for (const cli::Command& c : cli::commands()) {
        EXPECT_NE(cli::has_handler(c), outside.contains(c.verb)) << c.name();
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

// `main` is a function of go/main.go and of src/main.ts. An answer about the one that ranks
// first read as the answer about the other.
TEST_F(CliVerbs, ANameOfTwoSymbolsIsAnsweredForNone) {
    for (const std::vector<std::string_view>& args :
         {std::vector<std::string_view>{"symbol", "main"},
          {"relations", "main", "--limit", "3"},
          {"path", "main", "defaults"},
          {"path", "defaults", "main"}}) {
        const auto text = run(args);
        EXPECT_EQ(text.exit, Exit::usage) << args.front();
        EXPECT_EQ(text.out, "") << args.front();
        EXPECT_NE(text.err.find("\"main\" names 2 symbols: "), std::string::npos) << text.err;
        EXPECT_NE(text.err.find("(go/main.go:7) #"), std::string::npos) << text.err;
        EXPECT_NE(text.err.find("(src/main.ts:4) #"), std::string::npos) << text.err;

        auto as_json = args;
        as_json.push_back("--json");
        const auto next = run(as_json).json().root().require("next").elements();
        ASSERT_EQ(next.size(), 2U) << args.front();
        for (const auto& line : next) { // the same question, about one of them
            const auto words = shell_commands(line.as_string()).front();
            const auto one = run({words.begin() + 1, words.end()});
            EXPECT_TRUE(one.exit == Exit::ok || one.exit == Exit::verdict_false)
                << line.as_string() << one.out << one.err;
        }
    }
}

TEST_F(CliVerbs, TheImpactOfANameOfTwoSymbolsIsOfBoth) {
    const auto text = run({"impact", "main"});
    EXPECT_EQ(text.exit, Exit::ok) << text.err;
    EXPECT_NE(text.out.find("\"main\" names 2 symbols: "), std::string::npos) << text.out;
    EXPECT_NE(text.out.find("this is the impact of them all"), std::string::npos) << text.out;
    const auto doc = run({"impact", "main", "--json"}).json();
    EXPECT_EQ(doc.root().require("data").require("changed").elements().size(), 2U);
    EXPECT_EQ(run({"impact", "open_store"}).out.find(" names "), std::string::npos);
}

TEST_F(CliVerbs, OverloadsAreOneSymbol) {
    spit(repo() / "native/area.cpp", "int area(int side) {\n    return side * side;\n}\n\n"
                                     "int area(int a, int b) {\n    return a * b;\n}\n");
    ASSERT_EQ(run({"sync"}).exit, Exit::ok);
    const auto symbol = run({"symbol", "area", "--json"});
    EXPECT_EQ(symbol.exit, Exit::ok) << symbol.err;
    EXPECT_EQ(symbol.json().root().require("data").require("total").as_int(), 2) << symbol.out;
    const auto relations = run({"relations", "area"});
    EXPECT_EQ(relations.exit, Exit::ok);
    EXPECT_NE(relations.out.find("\"area\" also names 1 other symbol, not answered for here"),
              std::string::npos)
        << relations.out;
    const auto data = run({"relations", "area", "--json"}).json().root().require("data");
    EXPECT_EQ(data.require("overloads").elements().size(), 1U);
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

} // namespace
} // namespace ulsp::test
