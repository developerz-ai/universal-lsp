// Exports (JSONL, GraphML, SCIP and its comparison, F11/F12) and the piped-in
// history (co-change, blame, folded profiles; F13/F14) over the polyglot
// fixture. The protobuf reader must refuse malformed input by name.
#include "engine/index/export.hpp"
#include "engine/index/history.hpp"
#include "engine/index/scip_import.hpp"
#include "engine/rpc/json.hpp"
#include "index/protobuf.hpp"
#include "index_fixture.hpp"

#include <set>
#include <string_view>
#include <tuple>

namespace ulsp::test {
namespace {

namespace proto = indexer::proto;
using namespace std::string_view_literals;

TEST(EngineProtobuf, RoundTripsVarintsBytesAndPackedInts) {
    proto::Writer w;
    w.varint(1, 300);
    w.bytes(2, "héllo");
    w.packed(3, {0, 1, -1, 2147483647});
    proto::Reader r(w.data());
    proto::Field f;
    ASSERT_TRUE(r.next(f));
    EXPECT_EQ(f.number, 1U);
    EXPECT_EQ(f.value, 300U);
    ASSERT_TRUE(r.next(f));
    EXPECT_EQ(f.bytes, "héllo");
    ASSERT_TRUE(r.next(f));
    EXPECT_EQ(proto::Reader::int32s(f), (std::vector<std::int32_t>{0, 1, -1, 2147483647}));
    EXPECT_FALSE(r.next(f));
}

TEST(EngineProtobuf, MalformedInputIsANamedError) {
    proto::Field f;
    for (const std::string_view bad :
         {std::string_view("\x12\x05"
                           "ab"),                                           // bytes overrun
          std::string_view("\x08\xff\xff"),                                 // truncated varint
          std::string_view("\x08\x80\x80\x80\x80\x80\x80\x80\x80\x80\x02"), // uint64 overflow
          std::string_view("\x0b"),                                         // group wire type
          std::string_view("\x08\xff\xff\xff\xff\xff\xff\xff\xff"
                           "\xff\xff\x01")}) { // 11-byte varint
        proto::Reader r(bad);
        EXPECT_THROW(
            {
                while (r.next(f)) {
                }
            },
            proto::ProtobufError)
            << testing::PrintToString(std::string(bad));
    }
}

class ExportsHistory : public IndexFixture {
protected:
    void SetUp() override {
        index_ = open();
        snap_ = index_->settle().snapshot;
    }

    std::string handle(std::string_view name) const {
        const auto rows = indexer::resolve_symbol(*snap_, name);
        EXPECT_EQ(rows.size(), 1U) << name;
        return indexer::symbol_handle(*snap_, rows.front());
    }

    std::unique_ptr<indexer::WorkspaceIndex> index_;
    indexer::SnapshotPtr snap_;
};

TEST_F(ExportsHistory, JsonlAndGraphmlListEveryNodeAndEdge) {
    std::ostringstream jsonl;
    const auto counts = indexer::export_jsonl(*snap_, jsonl);
    EXPECT_GT(counts.nodes, 10U);
    EXPECT_GT(counts.edges, 10U);
    std::size_t lines = 0;
    std::istringstream in(jsonl.str());
    for (std::string line; std::getline(in, line); ++lines) {
        EXPECT_NO_THROW(static_cast<void>(rpc::JsonDoc::parse(line))) << line;
    }
    EXPECT_EQ(lines, counts.nodes + counts.edges);
    EXPECT_NE(jsonl.str().find("\"name\":\"parseConfig\""), std::string::npos);

    std::ostringstream graphml;
    const auto g = indexer::export_graphml(*snap_, graphml);
    EXPECT_EQ(g.nodes, counts.nodes);
    EXPECT_EQ(g.edges, counts.edges);
    EXPECT_NE(graphml.str().find("<data key=\"name\">Store.get</data>"), std::string::npos);
    EXPECT_TRUE(graphml.str().ends_with("</graphml>\n"));

    std::ostringstream again;
    static_cast<void>(indexer::export_jsonl(*snap_, again));
    EXPECT_EQ(again.str(), jsonl.str()) << "deterministic";
}

TEST_F(ExportsHistory, ScipExportComparesCleanAgainstItself) {
    std::ostringstream scip;
    const auto counts = indexer::export_scip(*snap_, repo(), scip);
    EXPECT_GT(counts.nodes, 5U);
    EXPECT_NE(scip.str().find("ulsp . . . `src/config.ts`/parseConfig()."), std::string::npos);
    const auto rows = indexer::resolve_symbol(*snap_, "Store.get");
    EXPECT_EQ(indexer::scip_symbol(*snap_, rows.front()), "ulsp . . . `pkg/store.py`/Store#get().");

    const auto cmp = indexer::compare_scip(*snap_, repo(), scip.str());
    EXPECT_EQ(cmp.documents, counts.nodes);
    EXPECT_EQ(cmp.documents_indexed, cmp.documents);
    EXPECT_EQ(cmp.definitions_matched, cmp.definitions);
    EXPECT_GT(cmp.references, 0U);
    for (const auto& m : cmp.missing_examples) {
        ADD_FAILURE() << "missing: " << m;
    }
    EXPECT_EQ(cmp.missing, 0U);
    EXPECT_EQ(cmp.confirmed + cmp.settled, cmp.references);
    EXPECT_THROW(static_cast<void>(indexer::compare_scip(*snap_, repo(), "\x12\x7f")), core::Error);
}

TEST_F(ExportsHistory, ScipExportUsesDeclarationNameAndEnclosingRanges) {
    const std::string line = "export function f() { return 1; }";
    spit(repo() / "one/range.ts", line + "\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    std::ostringstream out;
    static_cast<void>(indexer::export_scip(*snap_, repo(), out));
    const std::string bytes = out.str();
    proto::Reader index(bytes);
    proto::Field document;
    while (index.next(document)) {
        if (document.number != 2) {
            continue;
        }
        proto::Reader doc(document.bytes);
        proto::Field field;
        if (!doc.next(field) || field.number != 1 || field.bytes != "one/range.ts") {
            continue;
        }
        ASSERT_TRUE(doc.next(field));
        ASSERT_EQ(field.number, 2U);
        proto::Reader occurrence(field.bytes);
        std::vector<std::int32_t> name;
        std::vector<std::int32_t> enclosing;
        while (occurrence.next(field)) {
            if (field.number == 1) {
                name = proto::Reader::int32s(field);
            } else if (field.number == 7) {
                enclosing = proto::Reader::int32s(field);
            }
        }
        EXPECT_EQ(name, (std::vector<std::int32_t>{0, 16, 17}));
        EXPECT_EQ(enclosing, (std::vector<std::int32_t>{0, 7, static_cast<int>(line.size())}));
        return;
    }
    FAIL() << "one/range.ts had no SCIP document";
}

struct ScipSite {
    int line;
    int column;
    std::string symbol;
    int roles;
    int width = 1;
};

/// A SCIP index built by hand, as a compiler-backed indexer would.
std::string scip_index(const std::string& path, const std::vector<ScipSite>& occurrences,
                       int encoding = 1, bool unpacked = false) {
    proto::Writer doc;
    doc.bytes(1, path);
    for (const auto& [line, column, symbol, roles, width] : occurrences) {
        proto::Writer occ;
        if (unpacked) {
            for (const int v : {line, column, column + width}) {
                occ.varint(1, static_cast<std::uint64_t>(v));
            }
        } else {
            occ.packed(1, {line, column, column + width});
        }
        occ.bytes(2, symbol);
        occ.varint(3, static_cast<std::uint64_t>(roles));
        doc.bytes(2, occ.data());
    }
    doc.varint(6, static_cast<std::uint64_t>(encoding));
    proto::Writer index;
    index.bytes(2, doc.data());
    return index.data();
}

TEST_F(ExportsHistory, ScipComparisonUsesColumnsAndCountsEveryOccurrence) {
    const std::string line0 = "export function f(): number { return 1; } "
                              "export function g(): number { return 2; }";
    const std::string line2 = "export function use(): number { return f() + f() + g(); }";
    spit(repo() / "one/line.ts", line0 + "\n// h is defined nowhere ulsp sees\n" + line2 + "\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    const auto col = [](const std::string& text, const std::string& what, std::size_t nth = 0) {
        std::size_t at = text.find(what);
        while (nth-- > 0) {
            at = text.find(what, at + 1);
        }
        return static_cast<int>(at);
    };
    const auto scip =
        scip_index("one/line.ts", {{0, col(line0, "f("), "s f.", 1},
                                   {0, col(line0, "g("), "s g.", 1},
                                   {1, 3, "s h.", 1}, // inside a comment: no ulsp definition there
                                   {2, col(line2, "use("), "s use.", 1, 3},
                                   {2, col(line2, "f()"), "s f.", 8},
                                   {2, col(line2, "f()", 1), "s f.", 8},
                                   {2, col(line2, "g()"), "s g.", 8},
                                   {2, col(line2, "+ g") - 2, "s h.", 8}});
    const auto c = indexer::compare_scip(*snap_, repo(), scip);
    EXPECT_EQ(c.documents_indexed, 1U);
    EXPECT_EQ(c.definitions, 4U);
    EXPECT_EQ(c.definitions_matched, 3U) << "f and g share a line, not a definition";
    EXPECT_EQ(c.references, 4U) << "two calls to f are two references";
    EXPECT_EQ(c.confirmed, 3U);
    EXPECT_EQ(c.missing, 1U) << "a target ulsp never defined is missing, not dropped";
    ASSERT_EQ(c.missing_examples.size(), 1U);
    EXPECT_NE(c.missing_examples[0].find("s h. (no ulsp definition)"), std::string::npos);

    const auto none = indexer::compare_scip(*snap_, repo(), scip_index("not/indexed.ts", {}));
    EXPECT_EQ(none.references, 0U);

    // The same occurrences with the range unpacked: nothing is dropped.
    const auto unpacked = indexer::compare_scip(
        *snap_, repo(),
        scip_index("one/line.ts",
                   {{0, col(line0, "f("), "s f.", 1}, {2, col(line2, "f()"), "s f.", 8}}, 1, true));
    EXPECT_EQ(unpacked.definitions_matched, 1U);
    EXPECT_EQ(unpacked.confirmed, 1U);
}

TEST_F(ExportsHistory, ScipKeepsAMatchedDefinitionAndSkipsInvalidReferenceRanges) {
    const std::string declaration = "export function action() {}";
    spit(repo() / "one/unmatched.ts", "// action");
    spit(repo() / "one/action.ts",
         declaration + "\n" + "export function run() { action(); }\naction();\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    const auto scip = scip_index("one/unmatched.ts", {{0, 3, "s action.", 1, 6}}) +
                      scip_index("one/action.ts", {{0, 16, "s action.", 1, 6},
                                                   {1, 24, "s action.", 8, 6},
                                                   {2, 0, "s action.", 8, 6},
                                                   {20, 0, "s action.", 8, 6},
                                                   {2, 0, "s action.", 8, 100}});
    const auto c = indexer::compare_scip(*snap_, repo(), scip);
    EXPECT_EQ(c.definitions, 2U);
    EXPECT_EQ(c.definitions_matched, 1U);
    EXPECT_EQ(c.references, 2U);
    EXPECT_EQ(c.confirmed, 2U);
    EXPECT_EQ(c.missing, 0U);
}

TEST_F(ExportsHistory, ScipMatchesEachCallSiteAndRejectsStaleLocalExports) {
    const auto path = repo() / "one/sites.ts";
    spit(path, "export function f() {}\nexport function use() { f(); missing(); }\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    const auto provided =
        scip_index("one/sites.ts", {{0, 16, "s f.", 1}, {1, 24, "s f.", 8}, {1, 29, "s f.", 8, 7}});
    const auto interpreted = indexer::compare_scip(*snap_, repo(), provided);
    EXPECT_EQ(interpreted.references, 2U);
    EXPECT_EQ(interpreted.confirmed, 1U);
    EXPECT_EQ(interpreted.missing, 1U);

    std::ostringstream old;
    static_cast<void>(indexer::export_scip(*snap_, repo(), old));
    spit(path, "export function g() {}\nexport function use() { g(); missing(); }\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    ASSERT_EQ(indexer::resolve_symbol(*snap_, "g").size(), 1U);
    const auto stale = indexer::compare_scip(*snap_, repo(), old.str());
    EXPECT_EQ(stale.documents_stale, 1U);
}

TEST_F(ExportsHistory, ScipOfAnotherRevisionOrAnUnindexedNestedSymbolIsNotMatched) {
    const std::string text = "export function outer(): number {\n  let outerCount = 1;\n"
                             "  return outerCount;\n}\n";
    spit(repo() / "one/nest.ts", text);
    index_ = open();
    snap_ = index_->settle().snapshot;
    // The unindexed local begins with the name of the enclosing definition.
    const auto nested = indexer::compare_scip(
        *snap_, repo(),
        scip_index("one/nest.ts", {{0, 16, "s outer.", 1, 5}, {1, 6, "s outerCount.", 1, 10}}));
    EXPECT_EQ(nested.definitions, 2U);
    EXPECT_EQ(nested.definitions_matched, 1U);

    // A document whose embedded source is not what ulsp indexed is skipped.
    proto::Writer doc;
    doc.bytes(1, "one/nest.ts");
    doc.bytes(5, "// another revision\n" + text);
    proto::Writer index;
    index.bytes(2, doc.data());
    const auto stale = indexer::compare_scip(*snap_, repo(), index.data());
    EXPECT_EQ(stale.documents_stale, 1U);
    EXPECT_EQ(stale.documents_indexed, 0U);
}

TEST_F(ExportsHistory, ScipColumnsHonorTheDocumentPositionEncoding) {
    // 20 emoji before `g` on its line: UTF-16 columns are 2 per emoji, bytes 4.
    const std::string emoji = "/*🙂🙂🙂🙂🙂🙂🙂🙂🙂🙂🙂🙂🙂🙂🙂🙂🙂🙂🙂🙂*/ ";
    const std::string line0 = emoji + "export function g(): number { return 2; }";
    spit(repo() / "one/wide.ts", line0 + "\nexport function use(): number { return g(); }\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    const int utf16_g = 2 + 20 * 2 + 3 + 16; // "/*", emoji, "*/ ", "export function "
    const int use_call =
        static_cast<int>(std::string("export function use(): number { return ").size());
    const auto c = indexer::compare_scip(
        *snap_, repo(),
        scip_index("one/wide.ts", {{0, utf16_g, "s g.", 1}, {1, use_call, "s g.", 8}}, 2));
    EXPECT_EQ(c.definitions_matched, 1U);
    EXPECT_EQ(c.confirmed, 1U) << "the definition is found past the emoji, not inside the comment";
}

TEST_F(ExportsHistory, ScipSymbolsKeepOverloadsApart) {
    spit(repo() / "cpp/over.cpp", "int f(int x) { return x; }\nint f(double x) { return 1; }\n"
                                  "int g() { return f(1) + f(2.0); }\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    std::set<std::string> symbols;
    for (const auto r : snap_->rows_of_file(*snap_->file_index("cpp/over.cpp"))) {
        if (snap_->symbols().name(r) == "f") {
            symbols.insert(indexer::scip_symbol(*snap_, r));
        }
    }
    EXPECT_EQ(symbols, (std::set<std::string>{"ulsp . . . `cpp/over.cpp`/f().",
                                              "ulsp . . . `cpp/over.cpp`/f(+1)."}));
}

TEST_F(ExportsHistory, ScipExportRefusesASourceChangedSinceIndexing) {
    spit(repo() / "src/config.ts", "// a new first line\n" + slurp(repo() / "src/config.ts"));
    std::ostringstream out;
    EXPECT_THROW(static_cast<void>(indexer::export_scip(*snap_, repo(), out)), core::ConfigError);
}

TEST_F(ExportsHistory, CoChangeFromGitLog) {
    const auto log = indexer::parse_cochange("\0aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n\n"
                                             "src/config.ts\nsrc/main.ts\nnot/indexed.c\n\n"
                                             "\0bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\n\n"
                                             "src/config.ts\r\ntest/config.test.ts\n"
                                             "src/main.ts\n\n"
                                             "\0cccccccccccccccccccccccccccccccccccccccc\n"
                                             "\nsrc/log.ts\n"sv,
                                             *snap_, "");
    EXPECT_EQ(log.commits, 3U);
    EXPECT_EQ((log.pairs.at({"src/config.ts", "src/main.ts"})), 2U);
    EXPECT_EQ((log.pairs.at({"src/config.ts", "test/config.test.ts"})), 1U);
    EXPECT_EQ(log.pairs.size(), 3U);
    indexer::History::save(cache(), log);
    const auto h = indexer::History::load(cache());
    const auto with = h.cochanges("src/config.ts", 5);
    ASSERT_EQ(with.size(), 2U);
    EXPECT_EQ(with[0], (std::pair<std::string, std::uint32_t>{"src/main.ts", 2}));
    EXPECT_TRUE(h.cochanges("go/main.go", 5).empty());
}

TEST_F(ExportsHistory, CoChangeReadsOnlyFileLinesOfGitLog) {
    // Git's format emits a NUL-prefixed hash followed by file names, C-quoted
    // when they contain non-ASCII bytes.
    spit(repo() / "src/café.ts", "export const x = 1;\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    const auto log = indexer::parse_cochange("\0aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n\n"
                                             "\"src/caf\\303\\251.ts\"\nsrc/log.ts\n"sv,
                                             *snap_, "");
    EXPECT_EQ(log.commits, 1U);
    ASSERT_EQ(log.pairs.size(), 1U);
    EXPECT_EQ((log.pairs.at({"src/café.ts", "src/log.ts"})), 1U);

#ifndef _WIN32
    spit(repo() / "src/form\ffeed.ts", "export const f = 1;\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    const auto control = indexer::parse_cochange("\0aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n\n"
                                                 "\"src/form\\ffeed.ts\"\nsrc/log.ts\n"sv,
                                                 *snap_, "");
    EXPECT_EQ(control.pairs.size(), 1U);
#endif

    // A file named like a header or a commit line is still a file.
    spit(repo() / "commit deadbeef notes.ts", "export const n = 1;\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    const auto odd =
        indexer::parse_cochange("\0cccccccccccccccccccccccccccccccccccccccc\n\n"
                                "src/main.ts\ncommit deadbeef notes.ts\nsrc/log.ts\n"sv,
                                *snap_, "");
    EXPECT_EQ(odd.commits, 1U);
    EXPECT_EQ(odd.pairs.size(), 3U) << "three files, three pairs";
    EXPECT_EQ((odd.pairs.at({"src/log.ts", "src/main.ts"})), 1U);
    EXPECT_THROW(
        static_cast<void>(indexer::parse_cochange("commit deadbeef\n\nsrc/log.ts\n", *snap_, "")),
        core::ConfigError);

    // A commit over the cap counts every changed path, indexed or not.
    std::string big("\0bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\n\nsrc/config.ts\nsrc/main.ts\n"sv);
    for (int i = 0; i < 70; ++i) {
        big += "gen/f" + std::to_string(i) + ".ts\n";
    }
    const auto skipped = indexer::parse_cochange(big, *snap_, "");
    EXPECT_EQ(skipped.skipped_commits, 1U);
    EXPECT_TRUE(skipped.pairs.empty());
}

TEST_F(ExportsHistory, CoChangePathsAreRepositoryRelative) {
    // The workspace is `app/` in its repository: `app/src/config.ts` is ours,
    // the sibling `tools/src/config.ts` is not, whatever its suffix.
    const auto log = indexer::parse_cochange("\0aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n\n"
                                             "app/src/config.ts\napp/src/main.ts\n"
                                             "tools/src/config.ts\nsrc/log.ts\n"sv,
                                             *snap_, "app/");
    EXPECT_EQ(log.pairs.size(), 1U);
    EXPECT_EQ((log.pairs.at({"src/config.ts", "src/main.ts"})), 1U);
}

TEST_F(ExportsHistory, BlameNamesTheNewestLineOfEachDefinition) {
    const std::string porcelain = "1111111111111111111111111111111111111111 1 6 1\nauthor "
                                  "Ann\nauthor-time 200\ncommitter-time 100\n"
                                  "filename repo-root/pkg/store.py\n\tdef open_store():\n"
                                  "2222222222222222222222222222222222222222 2 7 1\nauthor "
                                  "Bob\nauthor-time 50\ncommitter-time 200\n"
                                  "filename repo-root/pkg/store.py\n\t    return Store()\n";
    const auto store = *snap_->file_index("pkg/store.py");
    const auto blame =
        indexer::parse_blame(porcelain, *snap_, store, slurp(repo() / "pkg/store.py"));
    ASSERT_EQ(blame.size(), 1U);
    EXPECT_EQ(blame[0].name, "open_store");
    EXPECT_EQ(blame[0].author, "Bob");
    EXPECT_EQ(blame[0].time, 200);
    indexer::History::save(cache(), blame, "pkg/store.py");
    const auto history = indexer::History::load(cache());
    const auto* b = history.blame(handle("open_store"));
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(b->commit, "2222222222222222222222222222222222222222");

    // SHA-256 object ids; another file's ingest keeps this file's rows.
    const std::string sha256(64, 'a');
    const auto service = indexer::parse_blame(
        sha256 + " 4 4 1\nauthor Cy\nauthor-time 300\nfilename old/name.py\n\tdef serve():\n",
        *snap_, *snap_->file_index("pkg/service.py"), slurp(repo() / "pkg/service.py"));
    ASSERT_EQ(service.size(), 1U) << "the line's final position, whatever file it came from";
    EXPECT_EQ(service[0].name, "serve");
    indexer::History::save(cache(), service, "pkg/service.py");
    const auto both = indexer::History::load(cache());
    EXPECT_NE(both.blame(handle("open_store")), nullptr);
    ASSERT_NE(both.blame(handle("serve")), nullptr);
    EXPECT_EQ(both.blame(handle("serve"))->commit, sha256);
}

TEST_F(ExportsHistory, FoldedProfilesCountSelfAndTotalPerDefinition) {
    const auto profile = indexer::parse_folded("main;serve;open_store 30\n"
                                               "main;serve 10\n"
                                               "main;libc_read 5\n"
                                               "serve (pkg/service.py:5);Store.get 7\n"
                                               "garbage line\n",
                                               *snap_);
    EXPECT_EQ(profile.samples, 52U);
    EXPECT_EQ(profile.unmapped, 5U) << "libc_read is not in the workspace";
    ASSERT_FALSE(profile.rows.empty());
    EXPECT_EQ(profile.rows[0].name, "serve");
    EXPECT_EQ(profile.rows[0].total, 47U);
    EXPECT_EQ(profile.rows[0].self, 10U);
    indexer::History::save(cache(), profile);
    const auto h = indexer::History::load(cache());
    EXPECT_EQ(h.hottest(1), std::vector<std::string>{handle("serve")});
    ASSERT_NE(h.samples(handle("open_store")), nullptr);
    EXPECT_EQ(h.samples(handle("open_store"))->self, 30U);
}

TEST_F(ExportsHistory, ACorruptHistoryFileNamesTheIngestThatRewritesIt) {
    spit(cache() / "history" / "samples.tsv", "not\ta\trow\n");
    try {
        static_cast<void>(indexer::History::load(cache()));
        FAIL() << "expected ConfigError";
    } catch (const core::ConfigError& e) {
        EXPECT_NE(std::string(e.what()).find("ulsp ingest-profile"), std::string::npos);
    }
    EXPECT_TRUE(indexer::History::load(scratch_.path() / "nowhere").empty());

    // Each blamed file is stored apart: re-ingesting one repairs it, and the
    // other files' blame (written concurrently or not) is never rewritten.
    indexer::History::save(cache(), {{"#keep", "pkg/service.py", "serve", "Ann", 5, "c0ffee"}},
                           "pkg/service.py");
    indexer::History::save(cache(), {{"#old", "pkg/store.py", "open_store", "Al", 1, "dead"}},
                           "pkg/store.py");
    for (const auto& e : fs::directory_iterator(cache() / "history" / "blame")) {
        if (slurp(e.path()).find("#old") != std::string::npos) {
            spit(e.path(), "broken row\n");
        }
    }
    EXPECT_THROW(static_cast<void>(indexer::History::load(cache(), indexer::History::Part::blame)),
                 core::ConfigError);
    indexer::History::save(cache(), {{"#new", "pkg/store.py", "open_store", "Bo", 9, "beef"}},
                           "pkg/store.py");
    const auto repaired = indexer::History::load(cache(), indexer::History::Part::blame);
    ASSERT_NE(repaired.blame("#keep"), nullptr);
    ASSERT_NE(repaired.blame("#new"), nullptr);

    // Cells round-trip whatever a path holds.
    indexer::History::save(cache(), {{"#tab", "odd\tname\\x.py", "f", "A\nB", 2, "c"}},
                           "odd\tname\\x.py");
    const auto stored = indexer::History::load(cache(), indexer::History::Part::blame);
    const auto* odd = stored.blame("#tab"); // a pointer into `stored`: kept alive above
    ASSERT_NE(odd, nullptr);
    EXPECT_EQ(odd->path, "odd\tname\\x.py");
    EXPECT_EQ(odd->author, "A\nB");
    // ...and reach a terminal without their control characters.
    const auto shown = indexer::History::load(cache(), indexer::History::Part::blame)
                           .describe("#tab", "odd\tname\\x.py", "");
    EXPECT_NE(shown.find(" by A?B (c)"), std::string::npos) << shown;
}

} // namespace
} // namespace ulsp::test
