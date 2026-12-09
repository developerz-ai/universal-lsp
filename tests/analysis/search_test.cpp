// The search building blocks one by one: query parsing, trigram postings,
// prefix array, fuzzy and typo scoring, the interval index, PageRank.
#include "analysis/index/interval_index.hpp"
#include "analysis/rank/pagerank_job.hpp"
#include "analysis/search/fuzzy.hpp"
#include "analysis/search/prefix.hpp"
#include "analysis/search/query_parse.hpp"
#include "analysis/search/trigram.hpp"
#include "analysis/support/bytes.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::analysis;
using search::parse_query;
using search::split_identifier;

// Saved search indexes are varint-coded: every 64-bit value round-trips, and
// a tenth byte carrying bits past bit 63 is refused, never silently truncated.
TEST(Bytes, VarintsRoundTripAndRejectBitsPastSixtyFour) {
    BytesOut out;
    for (const std::uint64_t v : {0ULL, 127ULL, 128ULL, 0xffffffffULL, ~0ULL}) {
        out.varint(v);
    }
    const std::string bytes = out.take();
    BytesIn in(bytes, "test");
    for (const std::uint64_t v : {0ULL, 127ULL, 128ULL, 0xffffffffULL, ~0ULL}) {
        EXPECT_EQ(in.varint(), v);
    }
    in.expect_done();
    const std::string over = std::string(9, '\xff') + '\x02';
    BytesIn bad(over, "test");
    EXPECT_THROW(static_cast<void>(bad.varint()), ulsp::core::InvariantError);
}

TEST(QueryParse, SplitsIdentifiersAtCamelSnakeDigitAndAcronymBoundaries) {
    EXPECT_EQ(split_identifier("parseHTTPRequest2_v"),
              (std::vector<std::string>{"parse", "http", "request", "2", "v"}));
    EXPECT_EQ(split_identifier("find_by_email"), (std::vector<std::string>{"find", "by", "email"}));
}

TEST(QueryParse, SeparatesPathQualifiedNamesAndQuestionWords) {
    const auto q = parse_query("src/app.ts:App.run");
    EXPECT_EQ(q.path, "src/app.ts");
    EXPECT_EQ(q.qualified, (std::vector<std::string>{"App.run"}));
    EXPECT_EQ(q.names, (std::vector<std::string>{"run"}));

    const auto cpp = parse_query("Store::get");
    EXPECT_EQ(cpp.qualified, (std::vector<std::string>{"Store.get"}));

    const auto nl = parse_query("where is the config loaded?");
    EXPECT_TRUE(nl.question);
    EXPECT_EQ(nl.names, (std::vector<std::string>{"config", "loaded"}));
    EXPECT_EQ(nl.terms, (std::vector<std::string>{"config", "load"}));
}

TEST(QueryParse, StemmingMeetsInOneForm) {
    EXPECT_EQ(search::stem("handled"), search::stem("handle"));
    EXPECT_EQ(search::stem("parses"), search::stem("parse"));
    EXPECT_EQ(search::stem("entries"), search::stem("entry"));
}

TEST(Trigram, SegmentHeadsLetAbbreviationsMatch) {
    search::TrigramIndex t;
    t.add(0, "parseConfig");
    t.add(1, "persistCache");
    t.add(2, "loadUser");
    t.finish();
    EXPECT_EQ(t.all_of("pcon", 10), (std::vector<std::uint32_t>{0}));
    EXPECT_EQ(t.all_of("parcon", 10), (std::vector<std::uint32_t>{0}));
    EXPECT_EQ(t.all_of("p", 10), (std::vector<std::uint32_t>{0, 1}));
    EXPECT_TRUE(t.all_of("zzz", 10).empty());
}

TEST(Trigram, PostingsSurviveBlockBoundariesAndGalloping) {
    search::TrigramIndex t;
    for (std::uint32_t r = 0; r < 1000; ++r) {
        t.add(r, r % 3 == 0 ? "alphaBeta" + std::to_string(r) : "gamma" + std::to_string(r));
    }
    t.finish();
    const auto rows = t.all_of("alphabeta", 10000);
    ASSERT_EQ(rows.size(), 334U);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        EXPECT_EQ(rows[i], i * 3);
    }
    // `a9` intersects a long list with a short one, through the skips.
    const auto narrow = t.all_of("alphabeta99", 10000);
    for (const auto r : narrow) {
        EXPECT_TRUE(r == 99 || (r >= 990 && r <= 999)) << r;
    }
    BytesOut out;
    t.save(out);
    const auto bytes = out.take();
    BytesIn in(bytes, "test trigram postings");
    search::TrigramIndex restored;
    restored.load(in, 1000);
    in.expect_done();
    EXPECT_EQ(restored.all_of("alphabeta", 10000), rows);
    EXPECT_EQ(restored.all_of("alphabeta99", 10000), narrow);
}

TEST(Trigram, SomeOfFindsATypo) {
    search::TrigramIndex t;
    t.add(0, "SessionManager");
    t.add(1, "Session");
    t.finish();
    const auto rows = t.some_of("SessionManger", 3, 2, 10);
    EXPECT_NE(std::ranges::find(rows, 0U), rows.end());
}

TEST(Prefix, ExactIgnoresCaseAndSeparators) {
    search::PrefixIndex p;
    p.add(0, "parse_config");
    p.add(1, "parseConfigFile");
    p.add(2, "ParseConfig");
    p.finish();
    EXPECT_EQ(p.exact("parseConfig"), (std::vector<std::uint32_t>{0, 2}));
    EXPECT_EQ(p.prefix("parsecon", 1), (std::vector<std::uint32_t>{0}));
}

TEST(Fuzzy, PrefersHeadsAndContiguity) {
    const auto head = search::fuzzy_match("pc", "parseConfig");
    const auto middle = search::fuzzy_match("pc", "specific");
    ASSERT_TRUE(head && middle);
    EXPECT_GT(*head, *middle);
    EXPECT_EQ(search::fuzzy_match("parseConfig", "parse_config"), 1.0F);
    EXPECT_FALSE(search::fuzzy_match("xyz", "parseConfig").has_value());
}

TEST(Fuzzy, TypoMatchIsBoundedByLength) {
    EXPECT_TRUE(search::typo_match("Circel", "Circle").has_value());
    EXPECT_TRUE(search::typo_match("parseConfg", "parseConfigFile").has_value());
    EXPECT_FALSE(search::typo_match("Cat", "Car").has_value()) << "too short to guess";
    EXPECT_FALSE(search::typo_match("Circle", "Square").has_value());
}

TEST(IntervalIndex, FindsTheInnermostEnclosingDefinition) {
    const std::string text = "class A:\n"           // 0
                             "    def run(self):\n" // 1
                             "        x = 1\n"      // 2
                             "\n"                   // 3
                             "    y = 2\n"          // 4
                             "\n"                   // 5
                             "def f():\n"           // 6
                             "    pass\n";          // 7
    index::SymbolTable table;
    table.add_file("a.py", test::extract("python", text), text, {});
    const index::IntervalIndex idx(table);
    auto at = [&](std::uint32_t line) {
        const auto r = idx.at_line("a.py", line);
        return r ? std::string(table.qualified_name(*r)) : std::string("-");
    };
    EXPECT_EQ(at(2), "A.run");
    EXPECT_EQ(at(4), "A");
    EXPECT_EQ(at(5), "-");
    EXPECT_EQ(at(7), "f");
    EXPECT_FALSE(idx.at_line("missing.py", 0).has_value());
    const auto byte = idx.at_byte("a.py", static_cast<std::uint32_t>(text.find("x = 1")));
    ASSERT_TRUE(byte);
    EXPECT_EQ(table.qualified_name(*byte), "A.run");
}

TEST(SymbolTable, RemovingAFileTombstonesItsRows) {
    index::SymbolTable table;
    table.add_file("a.py", test::extract("python", "def f():\n    pass\n"), "", {});
    table.add_file("a.py", test::extract("python", "def g():\n    pass\n"), "", {});
    ASSERT_EQ(table.size(), 2U);
    EXPECT_FALSE(table.live(0));
    EXPECT_TRUE(table.live(1));
    EXPECT_EQ(table.rows_of("a.py").size(), 1U);
    EXPECT_NE(index::path_flags("src/foo.test.ts") & index::symbol_flags::test, 0);
    EXPECT_NE(index::path_flags("vendor/x/y.js") & index::symbol_flags::vendored, 0);
    // Every tree the engine excludes as vendored ranks low when a config re-includes it.
    for (const char* path :
         {"third_party/a.c", "external/a.c", "extern/a.c", "deps/a.ex", ".yarn/a.js",
          "bower_components/a.js", "Pods/a.m", "Carthage/a.swift", "src/__generated__/a.ts"}) {
        EXPECT_NE(index::path_flags(path) & index::symbol_flags::vendored, 0) << path;
    }
    EXPECT_EQ(index::path_flags("src/a.c") & index::symbol_flags::vendored, 0);
}

TEST(PageRank, ConvergesAndFavoursTheCalledNode) {
    // 0 -> 2, 1 -> 2, 2 -> 0
    rank::Csr csr;
    csr.in_offsets = {0, 1, 1, 3};
    csr.sources = {2, 0, 1};
    csr.weights = {1, 1, 1};
    csr.out_weight = {1, 1, 1};
    const auto r = rank::pagerank(csr, {});
    double sum = 0;
    for (const auto v : r) {
        sum += v;
    }
    EXPECT_NEAR(sum, 1.0, 1e-6);
    EXPECT_GT(r[2], r[0]);
    EXPECT_GT(r[0], r[1]);
    const std::vector<double> seed{0, 1, 0};
    const auto p = rank::pagerank(csr, seed);
    EXPECT_GT(p[1], r[1]) << "personalization pulls mass to the seed";
}

TEST(PageRank, JobRecomputesOnlyPastOnePercentOfEdgesChanged) {
    graph::CodeGraph g;
    std::map<std::string, std::string> files;
    std::string calls = "def hub():\n    pass\n\n";
    for (int i = 0; i < 200; ++i) {
        calls += "def f" + std::to_string(i) + "():\n    hub()\n\n";
    }
    files["a.py"] = calls;
    test::load(g, files);
    rank::PageRankJob job;
    EXPECT_TRUE(job.update(g));
    EXPECT_FALSE(job.update(g)) << "nothing changed";
    EXPECT_GT(job.score(*g.node("a.py", "hub")), job.score(*g.node("a.py", "f0")));
    test::feed(g, "b.py", "def solo():\n    pass\n");
    g.settle();
    EXPECT_FALSE(job.update(g)) << "one new file without edges is under 1%";
    std::string more;
    for (int i = 0; i < 20; ++i) {
        more += "def g" + std::to_string(i) + "():\n    solo()\n\n";
    }
    test::feed(g, "c.py", more);
    g.settle();
    EXPECT_TRUE(job.update(g));
    EXPECT_EQ(job.runs(), 2U);
}

} // namespace
