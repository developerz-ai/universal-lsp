#include "engine/index/architecture.hpp"
#include "engine/index/doc_mentions.hpp"
#include "engine/index/symbol_diff.hpp"
#include "engine/index/trace.hpp"
#include "engine/session/change_log.hpp"
#include "index_fixture.hpp"

namespace ulsp::test {
namespace {
using indexer::parse_trace;
using indexer::SymbolChangeKind;
using indexer::TraceFrame;

class AgentQueries : public IndexFixture {
protected:
    void SetUp() override {
        spit(repo() / "lib/main.ts", "export function other(): void {}\n");
        spit(repo() / "vendor-copy/src/main.ts", "export function copy(): void {}\n");
        spit(repo() / "docs/guide.md", "# Guide\n\nCall `parseConfig()` then `Store.get`.\n\n"
                                       "## Old\n`Store.fetch` is gone; `printf()` and `npm i`.\n\n"
                                       "```ts\n`parseConfig` in a fence\n```\n\n"
                                       "```py\ndef shown_once():\n    return 1\n```\n");
        spit(repo() / "pkg/unused.py", "def helper():\n    return 1\n\n\n"
                                       "class Thing:\n"
                                       "    def __repr__(self):\n        return 't'\n");
        index_ = open();
        snap_ = index_->settle().snapshot;
    }

    std::string name(indexer::Row r) const {
        return std::string(snap_->symbols().qualified_name(r));
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

TEST_F(AgentQueries, ExportIsPartOfTheSignatureState) {
    const indexer::SymbolState local{1, 2, 3, 4};
    auto exported = local;
    exported.exported = true;
    const indexer::SymbolDelta add{"f", "f.ts", "f", "function", local, exported};
    const indexer::SymbolDelta remove{"f", "f.ts", "f", "function", exported, local};
    EXPECT_EQ(add.change(), SymbolChangeKind::signature);
    EXPECT_EQ(remove.change(), SymbolChangeKind::signature);
    EXPECT_TRUE(indexer::compose({add}, {remove}).empty());
    auto move = add;
    move.after = local;
    ++move.after->line;
    EXPECT_FALSE(move.change());
    ++move.after->body;
    EXPECT_EQ(move.change(), SymbolChangeKind::body);
}

TEST_F(AgentQueries, TraceKeepsSpacedV8LocationsAndRequiresExactInsidePaths) {
    const auto parsed = parse_trace("    at parseConfig (/work/my repo/src/config.ts:3:10)\n"
                                    "    at parseConfig (file:///C:/repo/src/config.ts:3:10)\n");
    ASSERT_EQ(parsed.size(), 2U);
    EXPECT_EQ(parsed[0].path, "/work/my repo/src/config.ts");
    EXPECT_TRUE(parsed[0].v8_column);
#ifdef _WIN32
    EXPECT_EQ(parsed[1].path, "C:/repo/src/config.ts");
#endif
    const auto resolved = indexer::resolve_trace(
        *snap_, repo(),
        parse_trace("    at parseConfig (" + (repo() / "src/config.ts").string() +
                    ":3:10)\n    at missing (" + (repo() / "old/src/config.ts").string() +
                    ":3:10)\n"));
    ASSERT_EQ(resolved.size(), 2U);
    ASSERT_TRUE(resolved[0].symbol);
    EXPECT_EQ(name(*resolved[0].symbol), "parseConfig");
    EXPECT_FALSE(resolved[1].file);
}

TEST_F(AgentQueries, TraceFramesResolveToTheirEnclosingDefinitions) {
    const auto resolved = indexer::resolve_trace(
        *snap_, repo(),
        parse_trace("  File \"/srv/app/pkg/store.py\", line 3, in get\n"
                    "    at parseConfig (/ci/repo/src/config.ts:3:10)\n"
                    "  File \"/usr/lib/python3.12/json/decoder.py\", line 5\n"
                    "store.py:7\n"
                    "main.ts:4\n"));
    ASSERT_EQ(resolved.size(), 5U);
    ASSERT_TRUE(resolved[0].symbol.has_value());
    EXPECT_EQ(name(*resolved[0].symbol), "Store.get");
    ASSERT_TRUE(resolved[1].symbol.has_value());
    EXPECT_EQ(name(*resolved[1].symbol), "parseConfig");
    EXPECT_FALSE(resolved[2].file.has_value()) << "outside the workspace";
    ASSERT_TRUE(resolved[3].symbol.has_value()) << "a bare file name";
    EXPECT_EQ(name(*resolved[3].symbol), "open_store");
    EXPECT_TRUE(resolved[4].ambiguous) << "src/main.ts and lib/main.ts";

    const auto strict = indexer::resolve_trace(
        *snap_, repo(),
        parse_trace("/usr/lib/python3/service.py:6\nsrc/main.ts:5\n./pkg/store.py:3\n"));
    ASSERT_EQ(strict.size(), 3U);
    EXPECT_FALSE(strict[0].file.has_value()) << "a directory mismatch is another file";
    EXPECT_FALSE(strict[1].ambiguous) << "the exact workspace path wins over namesakes";
    ASSERT_TRUE(strict[1].symbol.has_value());
    EXPECT_EQ(name(*strict[1].symbol), "main");
    ASSERT_TRUE(strict[2].symbol.has_value());
    EXPECT_EQ(name(*strict[2].symbol), "Store.get");

    EXPECT_TRUE(indexer::resolve_trace(*snap_, repo(), parse_trace("a.py:1\n"), [] {
                    return true;
                }).empty());

    // The longest suffix wins over a shorter whole path; file URLs are decoded.
    spit(repo() / "store.py", "def top():\n    pass\n");
    spit(repo() / "third/pkg/store.py", "def vendored():\n    pass\n");
    spit(repo() / "my dir/main.js", "function f() {\n  return 1;\n}\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    const auto more =
        indexer::resolve_trace(*snap_, repo(),
                               parse_trace("  File \"/x/third/pkg/store.py\", line 1, in vendored\n"
                                           "    at f (file:///repo/my%20dir/main.js:2:7)\n"));
    ASSERT_EQ(more.size(), 2U);
    ASSERT_TRUE(more[0].file.has_value());
    EXPECT_EQ(snap_->files()[*more[0].file]->path, "third/pkg/store.py");
    ASSERT_TRUE(more[1].file.has_value());
    EXPECT_EQ(snap_->files()[*more[1].file]->path, "my dir/main.js");
    EXPECT_TRUE(more[0].suffix_only) << "/x/... is another checkout: a likely match";

    // Normalized first; a name alone under directories is no match; columns
    // pick between two definitions on one line; a compiler location keeps
    // the spaces in its path.
    spit(repo() / "one/line.js", "function a() { return 1; } function b() { return 2; }\n");
    spit(repo() / "my lib/store.ts", "export function s(): void {}\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    const auto edge = indexer::resolve_trace(
        *snap_, repo(),
        parse_trace("src/sub/../config.ts:3\n/usr/lib/store.py:1\n"
                    "    at a (one/line.js:1:16)\n    at b (one/line.js:1:43)\n"
                    "/repo/my lib/store.ts:1:3: error: boom\n" +
                    (repo() / "src/main.ts").string() + ":5\n"));
    ASSERT_EQ(edge.size(), 6U);
    ASSERT_TRUE(edge[0].file.has_value());
    EXPECT_EQ(snap_->files()[*edge[0].file]->path, "src/config.ts");
    EXPECT_FALSE(edge[1].file.has_value()) << "a library's store.py is not the root store.py";
    ASSERT_TRUE(edge[2].symbol.has_value());
    EXPECT_EQ(name(*edge[2].symbol), "a");
    ASSERT_TRUE(edge[3].symbol.has_value());
    EXPECT_EQ(name(*edge[3].symbol), "b");
    ASSERT_TRUE(edge[4].file.has_value());
    EXPECT_EQ(snap_->files()[*edge[4].file]->path, "my lib/store.ts");
    ASSERT_TRUE(edge[5].file.has_value());
    EXPECT_FALSE(edge[5].suffix_only) << "an absolute path under the workspace is exact";
}

// The number of a line is of the text that ran: `get`'s old line is in another function now.
TEST_F(AgentQueries, ATraceNamesTheFunctionWhereTheLineIsAnothers) {
    using Named = indexer::ResolvedFrame::Named;
    spit(repo() / "pkg/moved.py", "def alpha():\n    return 1\n\n\ndef bravo():\n    return 2\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    const auto frame = [&](int line, const std::string& in) {
        const auto all = indexer::resolve_trace(
            *snap_, repo(),
            parse_trace("  File \"/srv/pkg/moved.py\", line " + std::to_string(line) + in + "\n"));
        EXPECT_EQ(all.size(), 1U);
        return all.at(0);
    };
    const auto there = frame(6, ", in bravo");
    EXPECT_EQ(there.named, Named::there);
    const auto moved = frame(6, ", in alpha");
    EXPECT_EQ(moved.named, Named::elsewhere);
    ASSERT_TRUE(moved.symbol && moved.at_line);
    EXPECT_EQ(name(*moved.symbol), "alpha");
    EXPECT_EQ(name(*moved.at_line), "bravo");
    const auto gone = frame(6, ", in delta");
    EXPECT_EQ(gone.named, Named::nowhere);
    ASSERT_TRUE(gone.symbol);
    EXPECT_EQ(name(*gone.symbol), "bravo");
    const auto behind = frame(900, "");
    EXPECT_EQ(behind.lines, 6U);
    EXPECT_FALSE(behind.symbol);
    EXPECT_EQ(frame(3, "").lines, 0U) << "between two definitions";
    // Ruby says that `each` runs where it is called: the frame below has the place.
    spit(repo() / "till.rb", "def each\nend\n\ndef open(all)\n  all.each { |x| x }\nend\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    const auto ruby = indexer::resolve_trace(
        *snap_, repo(), parse_trace("till.rb:5:in `each'\ntill.rb:5:in `open'\n"));
    ASSERT_EQ(ruby.size(), 2U);
    EXPECT_EQ(ruby[0].named, Named::there);
    ASSERT_TRUE(ruby[0].symbol);
    EXPECT_EQ(name(*ruby[0].symbol), "open");
}

TEST_F(AgentQueries, TraceKeepsWholeNodeLocationsAndNormalizesWindowsSlashes) {
    spit(repo() / "my dir/main.js", "function spaced() {\n  return 1;\n}\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    const auto frames = parse_trace("    at my dir/main.js:2:7\nsrc\\main.ts:5\n");
    ASSERT_EQ(frames.size(), 2U);
    EXPECT_EQ(frames[0].path, "my dir/main.js");
    EXPECT_TRUE(frames[0].v8_column);
    const auto resolved = indexer::resolve_trace(*snap_, repo(), frames);
    ASSERT_TRUE(resolved[0].symbol);
    EXPECT_EQ(name(*resolved[0].symbol), "spaced");
    ASSERT_TRUE(resolved[1].file);
    EXPECT_FALSE(resolved[1].ambiguous);
    EXPECT_EQ(snap_->files()[*resolved[1].file]->path, "src/main.ts");
}

TEST_F(AgentQueries, AsyncV8LocationsKeepTheWorkspaceBoundary) {
    const auto existing = (repo() / "src/config.ts").generic_string();
    const auto missing = (repo() / "old/src/config.ts").generic_string();
    const auto frames =
        parse_trace("    at async " + existing + ":3:10\n    at async " + missing + ":3:10\n");
    ASSERT_EQ(frames.size(), 2U);
    EXPECT_EQ(frames[0].path, existing);
    EXPECT_EQ(frames[1].path, missing);
    EXPECT_TRUE(frames[0].v8_column);
    const auto resolved = indexer::resolve_trace(*snap_, repo(), frames);
    ASSERT_TRUE(resolved[0].file);
    EXPECT_FALSE(resolved[0].suffix_only);
    EXPECT_FALSE(resolved[1].file);
}

#if !defined(_WIN32) // a frame's path is not walked there (trace_path_win.hpp)
// The root is where the links lead; a trace has the path the program was started by, as
// `/tmp` and `/var` are on macOS.
TEST_F(AgentQueries, ATraceByALinkIsOfTheFilesItLeadsTo) {
    const auto root = fs::canonical(repo());
    const auto link = scratch_.path() / "link";
    fs::create_directory_symlink(root, link);
    fs::create_directory_symlink("src", root / "linked");
    fs::create_directory_symlink("/", root / "out");
    const auto resolved = indexer::resolve_trace(
        *snap_, root,
        parse_trace((link / "src/main.ts").string() + ":5\n" + (link / "src/gone.ts").string() +
                    ":3\n" + (link / "old/src/config.ts").string() + ":3\n" +
                    (root / "linked/config.ts").string() + ":3\n" +
                    (link / "linked/../pkg/store.py").string() + ":3\n" +
                    (root / "out/none/config.ts").string() + ":3\n" +
                    (link.parent_path() / "none/src/config.ts").string() + ":3\n"));
    ASSERT_EQ(resolved.size(), 7U);
    const auto path = [&](std::size_t i) {
        return resolved[i].file ? snap_->files()[*resolved[i].file]->path : "";
    };
    EXPECT_EQ(path(0), "src/main.ts");
    EXPECT_FALSE(resolved[0].suffix_only);
    for (const auto i : {1U, 2U, 5U}) {
        EXPECT_EQ(path(i), "") << i;
        EXPECT_TRUE(resolved[i].unindexed) << i << ": of this workspace, and no namesake";
    }
    EXPECT_EQ(path(3), "src/config.ts");
    EXPECT_EQ(path(4), "pkg/store.py");
    EXPECT_EQ(path(6), "src/config.ts");
    EXPECT_TRUE(resolved[6].suffix_only) << "of another checkout";
}
#endif

#if defined(_WIN32)
TEST_F(AgentQueries, WindowsAbsoluteTraceUsesTheWorkspaceVolumesPathRules) {
    spit(repo() / "root.js", "function root() {}\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    auto root = repo().generic_string();
    ASSERT_GT(root.size(), 2U);
    ASSERT_EQ(root[1], ':');
    root[0] = root[0] >= 'A' && root[0] <= 'Z' ? static_cast<char>(root[0] - 'A' + 'a')
                                               : static_cast<char>(root[0] - 'a' + 'A');
    auto alternate = root;
    const auto last = alternate.find_last_of('/');
    const auto letter = alternate.find_first_of("abcdefghijklmnopqrstuvwxyz", last + 1);
    ASSERT_NE(letter, std::string::npos);
    alternate[letter] = static_cast<char>(alternate[letter] - 'a' + 'A');
    const auto frames = parse_trace(root + "/root.js:1\n" + alternate + "/root.js:1\n" + root +
                                    "/old/src/config.ts:3\n");
    ASSERT_EQ(frames.size(), 3U);
    const auto resolved = indexer::resolve_trace(*snap_, repo(), frames);
    for (const auto i : {0U, 1U}) {
        ASSERT_TRUE(resolved[i].file);
        EXPECT_EQ(snap_->files()[*resolved[i].file]->path, "root.js");
        EXPECT_FALSE(resolved[i].suffix_only);
    }
    EXPECT_FALSE(resolved[2].file);
}
#endif

TEST_F(AgentQueries, V8TraceColumnsCountUtf16CodeUnits) {
    spit(repo() / "src/astral.js", "/*🙂🙂🙂🙂🙂🙂🙂🙂🙂🙂🙂🙂*/ function boom(){throw 0} "
                                   "function later(){}\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    const auto trace =
        indexer::resolve_trace(*snap_, repo(),
                               parse_trace("    at boom (src/astral.js:1:46)\n"
                                           "    at later (src/astral.js:1:70)\n"
                                           "src/astral.js:1:46: warning: unknown column units\n"));
    ASSERT_EQ(trace.size(), 3U);
    ASSERT_TRUE(trace[0].symbol);
    EXPECT_EQ(name(*trace[0].symbol), "boom");
    ASSERT_TRUE(trace[1].symbol);
    EXPECT_EQ(name(*trace[1].symbol), "later");
    ASSERT_TRUE(trace[2].symbol);
    EXPECT_EQ(name(*trace[2].symbol), "later") << "unknown formats resolve by line";
}

TEST_F(AgentQueries, DeclaredLayersReportCertainViolationsOnly) {
    const auto config = workspace::Config::parse("[layers.app]\n"
                                                 "paths = [\"src/main.ts\"]\n"
                                                 "may_use = [\"util\"]\n"
                                                 "[layers.util]\n"
                                                 "paths = [\"src/log.ts\", \"src/config.ts\"]\n",
                                                 "ulsp.toml", "");
    const auto violations = indexer::layer_violations(*snap_, config);
    ASSERT_FALSE(violations.empty());
    for (const auto& v : violations) {
        EXPECT_EQ(v.from_layer, "util");
        EXPECT_EQ(v.to_layer, "app");
        EXPECT_EQ(indexer::view(*snap_, v.from).path, "src/log.ts");
        EXPECT_EQ(indexer::view(*snap_, v.to).path, "src/main.ts");
        EXPECT_TRUE(indexer::certain(v.edge));
    }
    const auto allowed = workspace::Config::parse("[layers.app]\n"
                                                  "paths = [\"src/main.ts\"]\n"
                                                  "may_use = [\"util\"]\n"
                                                  "[layers.util]\n"
                                                  "paths = [\"src/log.ts\", \"src/config.ts\"]\n"
                                                  "may_use = [\"app\"]\n",
                                                  "ulsp.toml", "");
    EXPECT_TRUE(indexer::layer_violations(*snap_, allowed).empty());
    EXPECT_TRUE(indexer::layer_violations(*snap_, workspace::Config()).empty());
}

TEST_F(AgentQueries, UnreferencedSkipsEntrypointsTestsExportsAndDunders) {
    const auto& languages = analysis::parse::LanguageRegistry::builtin();
    std::vector<std::string> names;
    for (const auto r : indexer::unreferenced(*snap_, languages, {})) {
        names.push_back(name(r));
    }
    EXPECT_EQ(names, (std::vector<std::string>{"helper", "Thing"}));

    names.clear();
    for (const auto r : indexer::unreferenced(*snap_, languages, {true, {"src/"}})) {
        names.push_back(name(r));
    }
    EXPECT_EQ(names, std::vector<std::string>{"restart"}) << "exported, under src/ only";
}

TEST_F(AgentQueries, DocsMentionDefinitionsAndDriftShows) {
    const auto rows = indexer::resolve_symbol(*snap_, "parseConfig");
    ASSERT_EQ(rows.size(), 1U);
    const auto mentions = indexer::doc_mentions(*snap_, rows, 10).rows.at(0);
    ASSERT_EQ(mentions.size(), 1U);
    EXPECT_EQ(mentions[0].path, "docs/guide.md");
    EXPECT_EQ(mentions[0].line, 3U);
    EXPECT_EQ(mentions[0].section, "# Guide");
    const auto drift = indexer::doc_drift(*snap_).found;
    ASSERT_EQ(drift.size(), 1U);
    EXPECT_EQ(drift[0].span, "Store.fetch");
    EXPECT_EQ(drift[0].line, 6U);
}

TEST_F(AgentQueries, SymbolDiffTellsSignatureFromBodyAndIgnoresMoves) {
    const auto before = snap_;
    ASSERT_TRUE(index_->checkpoint().has_value());
    spit(repo() / "src/config.ts",
         "/** Parses the configuration file at `path`. */\n"
         "export function parseConfig(path: string, strict: boolean): Config {\n"
         "  return { path, verbose: defaults().verbose };\n"
         "}\n\n"
         "export function defaults(): Config {\n"
         "  return { path: \"/\", verbose: false };\n"
         "}\n\n"
         "export interface Config {\n  path: string;\n  verbose: boolean;\n}\n");
    spit(repo() / "src/log.ts", "import { main } from \"./main\";\n\n\n\n"
                                "export function log(message: string): void {\n"
                                "  console.log(message);\n}\n\n"
                                "export function fresh(): void {}\n");
    index_ = open(); // no watcher here: a fresh open walks the disk and finds the edits
    const auto after = index_->settle().snapshot;
    std::vector<std::string> changes;
    for (const auto& d : indexer::symbol_diff(*before, *after)) {
        ASSERT_TRUE(d.change().has_value()) << d.name;
        changes.push_back(std::string(to_string(*d.change())) + " " + d.path + " " + d.name);
    }
    EXPECT_EQ(changes, (std::vector<std::string>{
                           "signature src/config.ts parseConfig", "body src/config.ts defaults",
                           "removed src/log.ts restart", "added src/log.ts fresh"}));
    EXPECT_TRUE(indexer::symbol_diff(*after, *after).empty());

    // A bulk edit published in chunks: the partial publish is never a baseline,
    // so the edits survive into the next complete one.
    const auto at = [&](std::uint64_t epoch, std::size_t pending) {
        auto status = after->status();
        status.epoch = epoch;
        status.pending = pending;
        return indexer::IndexSnapshot::restatus(*after, status);
    };
    const std::uint64_t e = before->status().epoch;
    session::ChangeLog log;
    log.record(before);
    log.record(at(e + 1, 1));
    log.record(at(e + 2, 0));
    log.record(at(e + 3, 0)); // nothing changed: the epoch advances, nothing retained
    const auto since = log.since(e, e + 3);
    ASSERT_TRUE(since.has_value());
    EXPECT_EQ(since->size(), 4U);
    EXPECT_TRUE(log.since(e + 2, e + 3).value().empty());
    EXPECT_FALSE(log.since(e + 4, e + 3).has_value()) << "past the answer's own epoch";
    EXPECT_FALSE(log.since(e, e + 1).has_value()) << "a partial epoch is no endpoint";

    // Changed, then only moved: the composed answer has the current line.
    const auto moved_down = [&] {
        spit(repo() / "src/log.ts", "\n\n\n" + slurp(repo() / "src/log.ts"));
        index_ = open();
        return index_->settle().snapshot;
    }();
    EXPECT_TRUE(indexer::symbol_diff(*after, *moved_down).empty()) << "a move is no change";
    const auto moves = indexer::symbol_diff(*after, *moved_down, indexer::Moves::keep);
    ASSERT_FALSE(moves.empty());
    auto composed = indexer::compose(indexer::symbol_diff(*before, *after), moves);
    std::erase_if(composed, [](const auto& d) { return !d.change(); });
    const auto fresh = std::find_if(composed.begin(), composed.end(),
                                    [](const auto& d) { return d.name == "fresh"; });
    ASSERT_NE(fresh, composed.end());
    EXPECT_EQ(fresh->after->line, 12U) << "line 9 before the three blank lines";
    EXPECT_FALSE(log.since(e - 1, e + 3).has_value()) << "older than the history";
}

TEST(EngineSymbolDiff, PairsARemovedAndAnAddedDefinitionWithTheSameText) {
    const auto delta = [](std::string key, std::string kind, std::optional<std::uint64_t> before,
                          std::optional<std::uint64_t> after) {
        indexer::SymbolDelta d;
        d.key = std::move(key);
        d.kind = std::move(kind);
        if (before) {
            d.before = indexer::SymbolState{1, *before, 1, 0};
        }
        if (after) {
            d.after = indexer::SymbolState{1, *after, 1, 0};
        }
        return d;
    };
    const std::vector<indexer::SymbolDelta> deltas{
        delta("a.py#moved", "function", 7, std::nullopt),   // 0: leaves a.py
        delta("a.py#gone", "function", 8, std::nullopt),    // 1: no added twin
        delta("a.py#twin1", "function", 9, std::nullopt),   // 2, 3: the same text twice:
        delta("a.py#twin2", "function", 9, std::nullopt),   //    which one went to b.py?
        delta("a.py#edited", "function", 5, 6),             // 4: a body change is no side
        delta("b.py#moved", "function", std::nullopt, 7),   // 5: arrives from a.py
        delta("b.py#twin", "function", std::nullopt, 9),    // 6
        delta("b.py#new", "function", std::nullopt, 10),    // 7
        delta("b.py#Other", "class", std::nullopt, 8),      // 8: text of `gone`, another kind
        delta("a.py#again", "function", 11, std::nullopt),  // 9
        delta("a.py#again2", "function", std::nullopt, 11), // 10
    };
    const auto pairs = indexer::pair_moves(deltas);
    ASSERT_EQ(pairs.size(), 2U);
    EXPECT_EQ(pairs[0].removed, 0U);
    EXPECT_EQ(pairs[0].added, 5U);
    EXPECT_EQ(pairs[1].removed, 9U);
    EXPECT_EQ(pairs[1].added, 10U);
    EXPECT_TRUE(indexer::pair_moves({}).empty());
}

TEST(EngineSymbolDiff, ComposeKeepsTheFirstBeforeAndTheLastAfter) {
    const indexer::SymbolState a{1, 1, 1, 0};
    const indexer::SymbolState b{1, 2, 1, 0};
    const indexer::SymbolState c{2, 2, 1, 0};
    const auto delta = [](std::string key, std::optional<indexer::SymbolState> x,
                          std::optional<indexer::SymbolState> y) {
        return indexer::SymbolDelta{key, "p", key, "function", x, y};
    };
    const indexer::SymbolState exported{1, 1, 1, 0, true};
    EXPECT_EQ(delta("f", a, exported).change(), SymbolChangeKind::signature);
    EXPECT_EQ(delta("f", exported, a).change(), SymbolChangeKind::signature);
    EXPECT_TRUE(indexer::compose({delta("f", a, exported)}, {delta("f", exported, a)}).empty());
    const auto out =
        indexer::compose({delta("gone", std::nullopt, a), delta("f", a, b), delta("back", a, b)},
                         {delta("gone", a, std::nullopt), delta("f", b, c), delta("back", b, a),
                          delta("new", std::nullopt, c)});
    ASSERT_EQ(out.size(), 2U);
    EXPECT_EQ(out[0].key, "f");
    EXPECT_EQ(out[0].change(), SymbolChangeKind::signature);
    EXPECT_EQ(out[1].key, "new");
    EXPECT_EQ(out[1].change(), SymbolChangeKind::added);

    const indexer::SymbolState at10{1, 1, 10, 0};
    const indexer::SymbolState at20{1, 1, 20, 0};
    const indexer::SymbolState at30{1, 1, 30, 0};
    const indexer::SymbolState edited{1, 2, 30, 0};
    const auto moves = indexer::compose({delta("m", at10, at20)}, {delta("m", at20, at30)});
    ASSERT_EQ(moves.size(), 1U) << "a move survives composition";
    EXPECT_FALSE(moves[0].change().has_value());
    const auto then = indexer::compose(moves, {delta("m", at30, edited)});
    ASSERT_EQ(then.size(), 1U);
    EXPECT_EQ(then[0].change(), SymbolChangeKind::body);
    EXPECT_EQ(then[0].before->line, 10U);
    EXPECT_EQ(then[0].after->line, 30U);
}
} // namespace
} // namespace ulsp::test
