// Exports (JSONL, GraphML, SCIP and its comparison, F11/F12) and the piped-in
// history (co-change, blame, folded profiles; F13/F14) over the polyglot
// fixture. The protobuf reader must refuse malformed input by name.
#include "engine/index/export.hpp"
#include "engine/index/scip_import.hpp"
#include "engine/rpc/json.hpp"
#include "exports_history_fixture.hpp"
#include "index/protobuf.hpp"

#include <optional>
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
                       int encoding = 1, bool unpacked = false,
                       std::optional<std::string_view> source = std::nullopt) {
    proto::Writer doc;
    doc.bytes(1, path);
    if (source) {
        doc.bytes(5, *source);
    }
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
    const auto scip = scip_index("one/line.ts",
                                 {{0, col(line0, "f("), "s f.", 1},
                                  {0, col(line0, "g("), "s g.", 1},
                                  {1, 3, "s h.", 1}, // inside a comment: no ulsp definition there
                                  {2, col(line2, "use("), "s use.", 1, 3},
                                  {2, col(line2, "f()"), "s f.", 8},
                                  {2, col(line2, "f()", 1), "s f.", 8},
                                  {2, col(line2, "g()"), "s g.", 8},
                                  {2, col(line2, "+ g") - 2, "s h.", 8}},
                                 1, false, slurp(repo() / "one/line.ts"));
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
                   {{0, col(line0, "f("), "s f.", 1}, {2, col(line2, "f()"), "s f.", 8}}, 1, true,
                   slurp(repo() / "one/line.ts")));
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
    const auto scip = scip_index("one/unmatched.ts", {{0, 3, "s action.", 1, 6}}, 1, false,
                                 slurp(repo() / "one/unmatched.ts")) +
                      scip_index("one/action.ts",
                                 {{0, 16, "s action.", 1, 6},
                                  {1, 24, "s action.", 8, 6},
                                  {2, 0, "s action.", 8, 6},
                                  {20, 0, "s action.", 8, 6},
                                  {2, 0, "s action.", 8, 100}},
                                 1, false, slurp(repo() / "one/action.ts"));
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
        scip_index("one/sites.ts", {{0, 16, "s f.", 1}, {1, 24, "s f.", 8}, {1, 29, "s f.", 8, 7}},
                   1, false, slurp(path));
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

TEST_F(ExportsHistory, ScipConsidersEveryVerifiedDefinitionForASymbol) {
    const std::string declaration = "export function f() {}\n";
    const std::string second = declaration + "export function use() { f(); }\n";
    spit(repo() / "one/first.ts", declaration);
    spit(repo() / "one/second.ts", second);
    index_ = open();
    snap_ = index_->settle().snapshot;
    const auto first = scip_index("one/first.ts", {{0, 16, "s f.", 1}}, 1, false, declaration);
    const auto last =
        scip_index("one/second.ts", {{0, 16, "s f.", 1}, {1, 24, "s f.", 8}}, 1, false, second);
    for (const auto& documents : {first + last, last + first}) {
        const auto c = indexer::compare_scip(*snap_, repo(), documents);
        EXPECT_EQ(c.definitions_matched, 2U);
        EXPECT_EQ(c.references, 1U);
        EXPECT_EQ(c.confirmed, 1U);
        EXPECT_EQ(c.missing, 0U);
    }
}

/// One occurrence whose range is a SCIP 0.10 `typed_range` message (field 8 or 9).
std::string typed_occurrence(std::uint32_t field, const std::vector<int>& range,
                             const std::string& symbol, int roles,
                             const std::vector<int>& legacy = {}) {
    proto::Writer typed;
    for (std::uint32_t i = 0; i < range.size(); ++i) {
        if (range[i] != 0) { // proto3 omits a zero
            typed.varint(i + 1, static_cast<std::uint64_t>(range[i]));
        }
    }
    proto::Writer occ;
    occ.bytes(field, typed.data());
    if (!legacy.empty()) {
        occ.packed(1, legacy);
    }
    occ.bytes(2, symbol);
    occ.varint(3, static_cast<std::uint64_t>(roles));
    return occ.data();
}

// scip-go 0.2 writes only `typed_range`; where a producer sets both, the typed one wins.
TEST_F(ExportsHistory, ScipReadsTypedRanges) {
    const std::string text = "function f() {}\nexport function use() { f(); f(); f(); }\n";
    spit(repo() / "one/typed.ts", text);
    index_ = open();
    snap_ = index_->settle().snapshot;
    const auto compare = [&](const std::vector<std::string>& occurrences) {
        proto::Writer doc;
        doc.bytes(1, "one/typed.ts");
        doc.bytes(5, text);
        for (const auto& occ : occurrences) {
            doc.bytes(2, occ);
        }
        proto::Writer index;
        index.bytes(2, doc.data());
        return indexer::compare_scip(*snap_, repo(), index.data());
    };
    const auto c = compare({typed_occurrence(8, {0, 9, 10}, "s f.", 1),
                            typed_occurrence(8, {1, 24, 25}, "s f.", 8),
                            typed_occurrence(9, {1, 29, 1, 30}, "s f.", 8),
                            typed_occurrence(8, {1, 34, 35}, "s f.", 8, {0, 0, 1})});
    EXPECT_EQ(c.definitions_matched, 1U);
    EXPECT_EQ(c.references, 3U);
    EXPECT_EQ(c.confirmed, 3U);
    // An absent end column is 0, which lies before the start: no match, no crash.
    EXPECT_EQ(compare({typed_occurrence(8, {0, 9}, "s f.", 1)}).definitions_matched, 0U);

    // Protobuf merges a repeated message field by field; another variant of the
    // `oneof` replaces it, and what it then omits is 0 again.
    const auto call = [&](const std::vector<std::string>& ranges) {
        std::string occurrence;
        for (const auto& range : ranges) {
            occurrence += range;
        }
        return compare({typed_occurrence(8, {0, 9, 10}, "s f.", 1), occurrence}).confirmed;
    };
    EXPECT_EQ(
        call({typed_occurrence(8, {1, 24}, "s f.", 8), typed_occurrence(8, {0, 0, 25}, "s f.", 8)}),
        1U);
    EXPECT_EQ(call({typed_occurrence(9, {1, 29}, "s f.", 8),
                    typed_occurrence(9, {0, 0, 1, 30}, "s f.", 8)}),
              1U);
    EXPECT_EQ(call({typed_occurrence(8, {1, 24}, "s f.", 8),
                    typed_occurrence(9, {0, 0, 1, 25}, "s f.", 8)}),
              0U);
}

TEST_F(ExportsHistory, TextlessScipCannotProveReferencesAfterSameWidthRename) {
    const auto path = repo() / "one/rename.ts";
    spit(path, "export function f() {}\nexport function use() { f(); }\n");
    const auto old = scip_index("one/rename.ts", {{0, 16, "s f.", 1}, {1, 24, "s f.", 8}});
    spit(path, "export function g() {}\nexport function use() { g(); }\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    const auto cmp = indexer::compare_scip(*snap_, repo(), old);
    EXPECT_EQ(cmp.references, 1U);
    EXPECT_EQ(cmp.confirmed, 0U);
    EXPECT_EQ(cmp.unverified, 1U);
    // Positions still line up, here with a symbol of another name: a position-only
    // match, counted apart because it proves nothing.
    EXPECT_EQ(cmp.positional_confirmed, 1U);
    EXPECT_EQ(cmp.positional_settled + cmp.positional_missing, 0U);
    EXPECT_EQ(cmp.documents_unverified, 1U);
    EXPECT_EQ(cmp.definitions_matched, 0U);
    EXPECT_EQ(cmp.definitions_positional, 1U);
}

TEST_F(ExportsHistory, TextlessScipSplitsItsReferencesByPosition) {
    spit(repo() / "one/split.ts", "export function f() {}\n// h\nexport function use() { f(); }\n");
    index_ = open();
    snap_ = index_->settle().snapshot;
    const auto c = indexer::compare_scip(
        *snap_, repo(),
        scip_index(
            "one/split.ts",
            {{0, 16, "s f.", 1}, {1, 3, "s h.", 1}, {2, 24, "s f.", 8}, {2, 26, "s h.", 8}}));
    EXPECT_EQ(c.references, 2U);
    EXPECT_EQ(c.unverified, 2U);
    EXPECT_EQ(c.positional_confirmed, 1U);
    EXPECT_EQ(c.positional_missing, 1U);
    EXPECT_EQ(c.confirmed + c.settled + c.missing, 0U) << "nothing textless is called proven";
    EXPECT_TRUE(c.missing_examples.empty()) << "examples are evidence: verified references only";
}

TEST_F(ExportsHistory, ScipReferenceNeedsSourceEvidenceAtBothEnds) {
    const std::string caller = "import { build } from './callee';\n"
                               "export function use() { return build(); }\n";
    const std::string callee = "export function build() {}\n";
    spit(repo() / "one/caller.ts", caller);
    spit(repo() / "one/callee.ts", callee);
    index_ = open();
    snap_ = index_->settle().snapshot;

    const std::vector<ScipSite> build_definition{{0, 16, "s build.", 1, 5}};
    const auto check = [&](bool verify_caller, bool verify_callee, bool duplicate) {
        const auto document = [](std::string_view source, bool verify) {
            return verify ? std::optional(source) : std::nullopt;
        };
        const auto call = scip_index("one/caller.ts", {{1, 31, "s build.", 8, 5}}, 1, false,
                                     document(caller, verify_caller));
        const auto define = scip_index("one/callee.ts", build_definition, 1, false,
                                       document(callee, verify_callee));
        const auto textless =
            duplicate ? scip_index("one/callee.ts", build_definition) : std::string{};
        return indexer::compare_scip(*snap_, repo(), call + textless + define);
    };
    EXPECT_EQ(check(true, false, false).unverified, 1U);
    EXPECT_EQ(check(false, true, false).unverified, 1U);
    const auto verified = check(true, true, true);
    EXPECT_EQ(verified.references, 1U);
    EXPECT_EQ(verified.confirmed, 1U);
    EXPECT_EQ(verified.unverified, 0U);
    EXPECT_EQ(verified.positional_confirmed, 0U);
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
    EXPECT_EQ(nested.definitions_matched, 0U);
    EXPECT_EQ(nested.definitions_positional, 1U);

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
        scip_index("one/wide.ts", {{0, utf16_g, "s g.", 1}, {1, use_call, "s g.", 8}}, 2, false,
                   slurp(repo() / "one/wide.ts")));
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

} // namespace
} // namespace ulsp::test
