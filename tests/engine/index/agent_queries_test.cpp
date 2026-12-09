// The agent power queries over one snapshot (plan 101 slice 21): stack
// trace parsing and resolution (F7), declared layer violations (F6),
// unreferenced-code candidates (F8) and the symbol-level diff (F5).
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

std::vector<std::string> frames(std::string_view text) {
    std::vector<std::string> out;
    for (const TraceFrame& f : parse_trace(text)) {
        out.push_back(f.path + ":" + std::to_string(f.line) + "@" + std::to_string(f.trace_line));
    }
    return out;
}

TEST(EngineTraceParse, ReadsEveryCommonFrameShape) {
    EXPECT_EQ(frames("Traceback (most recent call last):\n"
                     "  File \"/srv/app/pkg/store.py\", line 3, in get\n"
                     "    return key\n"
                     "KeyError: 'k'\n"),
              std::vector<std::string>{"/srv/app/pkg/store.py:3@2"});
    EXPECT_EQ(frames("Exception in thread \"main\" java.lang.NullPointerException\n"
                     "\tat com.x.Store.get(Store.java:12)\n"
                     "\tat com.x.Main.main(Main.java:5)\n"
                     "\tat java.base/jdk.internal.Native.invoke(Native Method)\n"),
              (std::vector<std::string>{"Store.java:12@2", "Main.java:5@3"}));
    EXPECT_EQ(frames("TypeError: x is undefined\n"
                     "    at parseConfig (/ci/repo/src/config.ts:3:10)\n"
                     "    at file:///ci/repo/src/main.ts:5:18\n"
                     "    at node:internal/main:1:1\n"),
              (std::vector<std::string>{"/ci/repo/src/config.ts:3@2", "/ci/repo/src/main.ts:5@3"}));
    EXPECT_EQ(frames("goroutine 1 [running]:\n"
                     "main.greet(...)\n"
                     "\t/go/src/app/go/main.go:4 +0x1d\n"),
              std::vector<std::string>{"/go/src/app/go/main.go:4@3"});
    EXPECT_EQ(frames("thread 'main' panicked at src/lib.rs:7:5:\n"
                     "   3: app::run\n"
                     "             at ./src/lib.rs:7:5\n"),
              (std::vector<std::string>{"src/lib.rs:7@1", "./src/lib.rs:7@3"}));
    EXPECT_EQ(frames("    #3 0x55d4 in Store::get(int) /b/src/store.cc:41:7\n"),
              std::vector<std::string>{"/b/src/store.cc:41@1"});
}

TEST(EngineTraceParse, LineEndingsAndEdgesOfTheText) {
    EXPECT_EQ(frames("a.py:1\r\nb.py:2\r\n"), (std::vector<std::string>{"a.py:1@1", "b.py:2@2"}));
    EXPECT_EQ(frames("a.py:1"), std::vector<std::string>{"a.py:1@1"}) << "no final newline";
    EXPECT_TRUE(frames("").empty());
    EXPECT_TRUE(frames("\n\n").empty());
    EXPECT_EQ(frames("C:\\work\\app\\main.py:9\n"),
              std::vector<std::string>{"C:\\work\\app\\main.py:9@1"});
    EXPECT_EQ(frames("my lib/store.ts:1:3: error: boom\n"),
              std::vector<std::string>{"my lib/store.ts:1@1"});
    EXPECT_EQ(frames("src/ü/日本.ts:2:1 🙂\n"), std::vector<std::string>{"src/ü/日本.ts:2@1"});
}

TEST(EngineTraceParse, KeepsCompletePathsWithLocationDecorations) {
    EXPECT_EQ(frames("src/app/(auth)/page.ts:3:10: error\n"
                     "  --> my lib/main.rs:5:6\n"
                     "  #3 0x55d4 in Store::get(int) /work/my repo/src/store.cc:41:7\n"),
              (std::vector<std::string>{"src/app/(auth)/page.ts:3@1", "my lib/main.rs:5@2",
                                        "/work/my repo/src/store.cc:41@3"}));
    const auto js = parse_trace("  at run (file:///repo/main.mjs?v=2:3:10)\n"
                                "  at file:///repo/a%23b.js?q=x:12#run:5:17\n");
    ASSERT_EQ(js.size(), 2U);
    EXPECT_EQ(js[0].path, "/repo/main.mjs");
    EXPECT_EQ(js[1].path, "/repo/a#b.js");
    EXPECT_EQ(js[1].line, 5U);
    EXPECT_EQ(js[1].column, 17U);
}

TEST(EngineTraceParse, SkipsWhatIsNotAFrame) {
    EXPECT_TRUE(frames("listening on localhost:8080\n").empty()) << "no file extension";
    EXPECT_TRUE(frames("GET https://example.com:443/a.js:1\n").empty()) << "a URL";
    EXPECT_TRUE(frames("a.py:0\n").empty()) << "lines are 1-based";
    EXPECT_TRUE(frames("a.py:99999999999999999999\n").empty()) << "overflow";
    EXPECT_TRUE(frames("12:30:01 ready\n").empty());
}

std::vector<std::string> spans(std::string_view md) {
    std::vector<std::string> out;
    for (const auto& s : indexer::code_spans(md)) {
        out.push_back(std::to_string(s.line) + ":" + s.text + "@" + s.section);
    }
    return out;
}

TEST(EngineCodeSpans, InlineSpansOutsideCodeBlocks) {
    EXPECT_EQ(spans("# Title\r\nUse `a` and ``b`c`` and `` `d` ``.\r\n"),
              (std::vector<std::string>{"2:a@# Title", "2:b`c@# Title", "2:`d`@# Title"}));
    EXPECT_EQ(spans("```ts\n`no`\n```\n~~~~\n`no`\n```\n`still no`\n~~~~\n`yes`"),
              std::vector<std::string>{"9:yes@"})
        << "a fence closes only on its own marker, at least as long; no final newline";
    EXPECT_EQ(spans("para\n\n    `code`\n    `code`\n\n## Two ##\n`x`\n"),
              std::vector<std::string>{"7:x@## Two"});
    // CommonMark: the first backtick pairs with the next one; a lone `` run is literal.
    EXPECT_EQ(spans("first ` tick and `then`\n``\n`🙂`"),
              (std::vector<std::string>{"1:tick and@", "3:🙂@"}));
    EXPECT_TRUE(spans("").empty());
    EXPECT_EQ(spans("> ```ts\n> `quoted code`\n> ```\n> `quoted prose`\n"),
              std::vector<std::string>{"4:quoted prose@"})
        << "a fence inside a blockquote is still a fence";
    EXPECT_EQ(spans("> ```\n> `in code`\n\n`after the quote`\n"),
              std::vector<std::string>{"4:after the quote@"})
        << "an unclosed quoted fence ends with its blockquote";
    EXPECT_EQ(spans("- item\n\n  ```ts\n  `listed code`\n  ```\n- `item prose`\n"),
              std::vector<std::string>{"6:item prose@"})
        << "a fence inside a list item is code";
    EXPECT_EQ(spans("<!--\n`hidden`\n-->\n\nShown `x` <!-- `also hidden` -->\n"),
              std::vector<std::string>{"5:x@"})
        << "HTML comments are not rendered";
    EXPECT_EQ(spans("The marker `<!--` precedes `Store.gone`. <!-- `hidden`\n"
                    "still hidden `x` --> then `Store.kept`.\n"),
              (std::vector<std::string>{"1:<!--@", "1:Store.gone@", "2:Store.kept@"}));
    EXPECT_EQ(spans("See `\nStore.gone ` for details.\n"),
              std::vector<std::string>{"1:Store.gone@"});
    EXPECT_EQ(spans("<span title=\"`Store.gone`\">text</span> and `Store.kept`.\n"),
              std::vector<std::string>{"1:Store.kept@"});
    EXPECT_EQ(spans("> See `\n> Store.gone ` then `Store.kept`.\n"),
              (std::vector<std::string>{"1:Store.gone@", "2:Store.kept@"}));
    EXPECT_EQ(spans("Escaped \\`literal and `Store.kept`.\n"),
              std::vector<std::string>{"1:Store.kept@"});
    EXPECT_EQ(spans("Title `t`\n=====\n\n`y`\n"),
              (std::vector<std::string>{"1:t@# Title `t`", "4:y@# Title `t`"}));
    EXPECT_EQ(spans("```a``` then `b`\n`c`\n"), (std::vector<std::string>{"1:a@", "1:b@", "2:c@"}))
        << "a backtick run with a backtick after it is an inline span, not a fence";
}

class AgentQueries : public IndexFixture {
protected:
    void SetUp() override {
        spit(repo() / "lib/main.ts", "export function other(): void {}\n");
        spit(repo() / "vendor-copy/src/main.ts", "export function copy(): void {}\n");
        spit(repo() / "docs/guide.md", "# Guide\n\nCall `parseConfig()` then `Store.get`.\n\n"
                                       "## Old\n`Store.fetch` is gone; `printf()` and `npm i`.\n\n"
                                       "```ts\n`parseConfig` in a fence\n```\n");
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

TEST(EngineTraceParse, DotNetFramesKeepTheFullPathAndLine) {
    const auto frames = parse_trace("   at App.Main() in /repo/my app/Program.cs:line 12\r\n"
                                    "   at A.B() in C:\\src\\Other.cs:line 23\n");
    ASSERT_EQ(frames.size(), 2U);
    EXPECT_EQ(frames[0].path, "/repo/my app/Program.cs");
    EXPECT_EQ(frames[0].line, 12U);
    EXPECT_EQ(frames[0].column, 0U);
    EXPECT_FALSE(frames[0].v8_column);
    EXPECT_EQ(frames[1].path, "C:\\src\\Other.cs");
    EXPECT_EQ(frames[1].line, 23U);
}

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
    const auto frames = parse_trace(root + "/root.js:1\n" + root + "/old/src/config.ts:3\n");
    ASSERT_EQ(frames.size(), 2U);
    const auto resolved = indexer::resolve_trace(*snap_, repo(), frames);
    ASSERT_TRUE(resolved[0].file);
    EXPECT_EQ(snap_->files()[*resolved[0].file]->path, "root.js");
    EXPECT_FALSE(resolved[0].suffix_only);
    EXPECT_FALSE(resolved[1].file);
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
    const auto mentions =
        indexer::doc_mentions(indexer::load_doc_spans(*snap_, repo()), *snap_, rows.front(), 10);
    ASSERT_EQ(mentions.size(), 1U);
    EXPECT_EQ(mentions[0].path, "docs/guide.md");
    EXPECT_EQ(mentions[0].line, 3U);
    EXPECT_EQ(mentions[0].section, "# Guide");
    const auto drift = indexer::doc_drift(indexer::load_doc_spans(*snap_, repo()), *snap_);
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
    const auto at = [&](std::uint64_t epoch, std::vector<std::string> pending) {
        auto status = after->status();
        status.epoch = epoch;
        status.pending = std::move(pending);
        return indexer::IndexSnapshot::restatus(*after, status);
    };
    const std::uint64_t e = before->status().epoch;
    session::ChangeLog log;
    log.record(before);
    log.record(at(e + 1, {"src/log.ts"}));
    log.record(at(e + 2, {}));
    log.record(at(e + 3, {})); // nothing changed: the epoch advances, nothing retained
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

TEST(EngineSymbolDiff, ComposeKeepsTheFirstBeforeAndTheLastAfter) {
    const indexer::SymbolState a{1, 1, 1};
    const indexer::SymbolState b{1, 2, 1};
    const indexer::SymbolState c{2, 2, 1};
    const auto delta = [](std::string key, std::optional<indexer::SymbolState> x,
                          std::optional<indexer::SymbolState> y) {
        return indexer::SymbolDelta{key, "#h", "p", key, "function", x, y};
    };
    // added then removed: nothing; body then signature: signature; changed back: nothing.
    const auto out =
        indexer::compose({delta("gone", std::nullopt, a), delta("f", a, b), delta("back", a, b)},
                         {delta("gone", a, std::nullopt), delta("f", b, c), delta("back", b, a),
                          delta("new", std::nullopt, c)});
    ASSERT_EQ(out.size(), 2U);
    EXPECT_EQ(out[0].key, "f");
    EXPECT_EQ(out[0].change(), SymbolChangeKind::signature);
    EXPECT_EQ(out[1].key, "new");
    EXPECT_EQ(out[1].change(), SymbolChangeKind::added);

    // Moved 10 -> 20 -> 30, then its body changed: one body change, from line 10, at 30.
    const indexer::SymbolState at10{1, 1, 10};
    const indexer::SymbolState at20{1, 1, 20};
    const indexer::SymbolState at30{1, 1, 30};
    const indexer::SymbolState edited{1, 2, 30};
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
