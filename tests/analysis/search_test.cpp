// The search building blocks one by one: query parsing, trigram postings,
// prefix array, fuzzy and typo scoring, the interval index, PageRank — each
// by example, then against a brute-force scan of generated names.
#include "analysis/index/interval_index.hpp"
#include "analysis/rank/pagerank_job.hpp"
#include "analysis/search/fuzzy.hpp"
#include "analysis/search/prefix.hpp"
#include "analysis/search/query_parse.hpp"
#include "analysis/search/symbol_search.hpp"
#include "analysis/search/trigram.hpp"
#include "analysis/support/bytes.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <tuple>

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

TEST(QueryParse, AMethodBeforeAPathIsTheRoutes) {
    const auto route = search::parse_query("what handles POST /queues/:name/pause");
    EXPECT_EQ(route.path, "/queues/:name/pause");
    EXPECT_EQ(route.method, "POST");
    EXPECT_EQ(route.names, std::vector<std::string>{"handles"});
    const auto name = search::parse_query("POST queue");
    EXPECT_EQ(name.method, "");
    EXPECT_EQ(name.names, (std::vector<std::string>{"POST", "queue"}));
}

TEST(QueryParse, ABracketAroundAWordIsNoCode) {
    const auto q = search::parse_query("what tells the runtime (Node, Cloudflare Workers) apart");
    EXPECT_EQ(q.words, (std::vector<std::string>{"tells", "runtime", "Node", "Cloudflare",
                                                 "Workers", "apart"}));
    EXPECT_EQ(search::parse_query("(Node)").names, std::vector<std::string>{"Node"});
    EXPECT_EQ(search::parse_query("run()").names, std::vector<std::string>{"run"});
    EXPECT_EQ(search::parse_query("(*Store).Get").names, std::vector<std::string>{"Get"});
}

// `which function opens it`: a function is looked for, not something about functions.
TEST(QueryParse, TheKindAskedForIsNoWordToFind) {
    using Terms = std::vector<std::string>;
    EXPECT_EQ(search::parse_query("which function opens the door").terms, (Terms{"open", "door"}));
    EXPECT_EQ(search::parse_query("how is a function opened").terms, (Terms{"function", "open"}));
    EXPECT_EQ(search::parse_query("which function").terms, (Terms{"function"}));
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
    table.add_file("a.py", test::extract("python", text), text);
    const index::IntervalIndex idx(table);
    auto at = [&](std::uint32_t line) {
        const auto r = idx.at_line("a.py", line);
        return r ? std::string(table.qualified_name(*r)) : std::string("-");
    };
    EXPECT_EQ(at(2), "A.run");
    EXPECT_EQ(at(4), "A.y"); // a class attribute is a field (plugins/python facts.scm)
    EXPECT_EQ(at(5), "-");
    EXPECT_EQ(at(7), "f");
    EXPECT_FALSE(idx.at_line("missing.py", 0).has_value());
    const auto byte = idx.at_byte("a.py", static_cast<std::uint32_t>(text.find("x = 1")));
    ASSERT_TRUE(byte);
    EXPECT_EQ(table.qualified_name(*byte), "A.run");
}

TEST(SymbolTable, RemovingAFileTombstonesItsRows) {
    index::SymbolTable table;
    table.add_file("a.py", test::extract("python", "def f():\n    pass\n"), "");
    table.add_file("a.py", test::extract("python", "def g():\n    pass\n"), "");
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
    csr.out_offsets = {0, 1, 2, 3};
    csr.targets = {2, 2, 0};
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
    graph::CodeGraph g{ulsp::analysis::parse::LanguageRegistry::builtin()};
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

// --- properties: every index against a brute-force scan of generated names ---

// Names shaped like code (camel, snake, Pascal, digits), from a small
// vocabulary so fragments are shared and whole names repeat.
std::vector<std::string> generated_names(std::uint32_t count, std::uint32_t seed) {
    constexpr std::array kWords{"parse", "load",  "config", "user",  "session", "token",
                                "cache", "http",  "server", "index", "graph",   "node",
                                "query", "error", "file",   "path",  "get",     "set"};
    std::mt19937 rng(seed);
    std::vector<std::string> out;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto style = rng() % 3;
        const auto words = 1 + rng() % 3;
        std::string name;
        for (std::uint32_t w = 0; w < words; ++w) {
            std::string word = kWords.at(rng() % kWords.size());
            if (style == 0 && w > 0) {
                name += '_';
            } else if (style == 2 || (style == 1 && w > 0)) {
                word[0] = static_cast<char>(word[0] - 'a' + 'A');
            }
            name += word;
        }
        if (rng() % 4 == 0) {
            name += std::to_string(rng() % 20);
        }
        out.push_back(std::move(name));
    }
    return out;
}

// Fragments of the names themselves: prefixes, infixes, whole names.
std::vector<std::string> fragments_of(const std::vector<std::string>& names, std::uint32_t seed) {
    std::mt19937 rng(seed);
    std::vector<std::string> out{"p", "pa", "se", "g", "zzz", "getset", ""};
    for (int i = 0; i < 120; ++i) {
        const auto norm = search::normalize(names[rng() % names.size()]);
        const auto start = i % 2 == 0 ? 0 : rng() % norm.size();
        out.push_back(norm.substr(start, 1 + rng() % 9));
    }
    return out;
}

TEST(TrigramProperty, AllOfIsExactlyTheRowsHavingEveryQueryToken) {
    const auto names = generated_names(3000, 1);
    search::TrigramIndex t;
    std::vector<std::vector<std::uint32_t>> tokens;
    for (std::uint32_t r = 0; r < names.size(); ++r) {
        t.add(r, names[r]);
        tokens.push_back(search::TrigramIndex::name_tokens(names[r]));
    }
    t.finish();
    BytesOut out;
    t.save(out);
    const auto bytes = out.take();
    BytesIn in(bytes, "test trigram postings");
    search::TrigramIndex restored;
    restored.load(in, names.size());
    in.expect_done();
    BytesOut again;
    restored.save(again);
    EXPECT_EQ(again.take(), bytes) << "a loaded index saves back to the same bytes";
    for (const auto& q : fragments_of(names, 2)) {
        const auto want_tokens = search::TrigramIndex::query_tokens(q);
        std::vector<std::uint32_t> want;
        for (std::uint32_t r = 0; r < names.size() && !want_tokens.empty(); ++r) {
            if (std::ranges::includes(tokens[r], want_tokens)) {
                want.push_back(r);
            }
        }
        EXPECT_EQ(t.all_of(q, 100000), want) << q;
        EXPECT_EQ(restored.all_of(q, 100000), want) << q;
        want.resize(std::min<std::size_t>(want.size(), 7));
        EXPECT_EQ(t.all_of(q, 7), want) << q << ": a limit keeps the lowest rows";
        EXPECT_TRUE(t.all_of(q, 0).empty()) << q;
    }
}

// some_of keeps the rows sharing the most query tokens. Between rows sharing
// equally many, the one that got to `min_shared` on an earlier token (tokens
// in ascending order) wins, then the lower row.
TEST(TrigramProperty, SomeOfKeepsTheRowsSharingMostTokens) {
    const auto names = generated_names(3000, 3);
    search::TrigramIndex t;
    std::vector<std::vector<std::uint32_t>> tokens;
    for (std::uint32_t r = 0; r < names.size(); ++r) {
        t.add(r, names[r]);
        tokens.push_back(search::TrigramIndex::name_tokens(names[r]));
    }
    t.finish();
    const auto rows = static_cast<std::uint32_t>(names.size());

    struct Shared {
        std::size_t count = 0;
        std::uint32_t reached_at = 0; // the token that made it min_shared
        std::uint32_t row = 0;
    };

    for (const auto& q : fragments_of(names, 4)) {
        const auto asked = search::TrigramIndex::query_tokens(q);
        for (const std::size_t min_shared : {std::size_t{1}, std::size_t{2}, std::size_t{4}}) {
            std::vector<Shared> best;
            for (std::uint32_t r = 0; r < rows; ++r) {
                std::vector<std::uint32_t> both;
                std::ranges::set_intersection(tokens[r], asked, std::back_inserter(both));
                if (both.size() >= min_shared) {
                    best.push_back({both.size(), both[min_shared - 1], r});
                }
            }
            std::ranges::sort(best, [](const Shared& a, const Shared& b) {
                return std::tuple(b.count, a.reached_at, a.row) <
                       std::tuple(a.count, b.reached_at, b.row);
            });
            for (const std::size_t limit :
                 {std::size_t{5}, std::size_t{300}, std::size_t{100000}}) {
                std::vector<std::uint32_t> want;
                for (std::size_t i = 0; i < best.size() && i < limit; ++i) {
                    want.push_back(best[i].row);
                }
                std::ranges::sort(want);
                EXPECT_EQ(t.some_of(q, min_shared, rows, limit), want)
                    << q << " min " << min_shared << " limit " << limit;
            }
        }
    }
}

TEST(PrefixProperty, ExactAndPrefixEqualAScanOfTheSortedNames) {
    const auto names = generated_names(3000, 5);
    search::PrefixIndex p;
    std::vector<std::pair<std::string, std::uint32_t>> sorted;
    for (std::uint32_t r = 0; r < names.size(); ++r) {
        p.add(r, names[r]);
        sorted.emplace_back(search::normalize(names[r]), r);
    }
    p.finish();
    std::ranges::sort(sorted);
    BytesOut out;
    p.save(out);
    const auto bytes = out.take();
    BytesIn in(bytes, "test prefix array");
    search::PrefixIndex restored;
    restored.load(in, names.size());
    in.expect_done();
    BytesOut again;
    restored.save(again);
    EXPECT_EQ(again.take(), bytes);
    for (const auto& q : fragments_of(names, 6)) {
        std::vector<std::uint32_t> exact;
        std::vector<std::pair<std::string, std::uint32_t>> starting;
        for (const auto& [name, r] : sorted) {
            if (name == q) {
                exact.push_back(r);
            }
            if (!q.empty() && name.starts_with(q)) {
                starting.emplace_back(name, r);
            }
        }
        EXPECT_EQ(p.exact(q), exact) << q;
        EXPECT_EQ(restored.exact(q), exact) << q;
        for (const std::size_t limit :
             {std::size_t{1}, std::size_t{8}, std::size_t{64}, std::size_t{100000}}) {
            // The first 4 x limit in name order, then the shortest names first.
            auto window = starting;
            window.resize(std::min(window.size(), limit * 4));
            std::ranges::stable_sort(window, {}, [](const auto& e) { return e.first.size(); });
            std::vector<std::uint32_t> want;
            for (std::size_t i = 0; i < window.size() && i < limit; ++i) {
                want.push_back(window[i].second);
            }
            EXPECT_EQ(p.prefix(q, limit), want) << q << " limit " << limit;
            EXPECT_EQ(restored.prefix(q, limit), want) << q << " limit " << limit;
            // A prefix answer holds every exact match it has room for.
            const auto got = p.prefix(q, limit);
            for (std::size_t i = 0; i < exact.size() && i < limit; ++i) {
                EXPECT_NE(std::ranges::find(got, exact[i]), got.end()) << q;
            }
        }
    }
}

bool subsequence(std::string_view pattern, std::string_view of) {
    std::size_t at = 0;
    for (const char c : of) {
        at += at < pattern.size() && pattern[at] == c ? 1U : 0U;
    }
    return at == pattern.size();
}

TEST(FuzzyProperty, MatchesExactlyTheSubsequencesAndOnlyEqualNamesScoreOne) {
    const auto names = generated_names(400, 7);
    for (const auto& q : fragments_of(names, 8)) {
        for (const auto& name : names) {
            const auto norm = search::normalize(name);
            const auto score = search::fuzzy_match(q, name);
            ASSERT_EQ(score.has_value(), !q.empty() && subsequence(q, norm)) << q << " " << name;
            if (score) {
                EXPECT_GT(*score, 0.0F) << q << " " << name;
                EXPECT_EQ(*score == 1.0F, q == norm) << q << " " << name;
                EXPECT_LE(*score, 1.0F);
            }
            if (const auto typo = search::typo_match(q, name)) {
                EXPECT_GT(*typo, 0.0F);
                EXPECT_LE(*typo, 0.8F) << "a forgiven typo never outranks a typed match";
            }
        }
    }
    // Long inputs are scored on their head: 32 pattern and 64 name characters.
    const std::string long_name(100, 'a');
    EXPECT_TRUE(search::fuzzy_match(std::string(40, 'a'), long_name).has_value());
    EXPECT_FALSE(search::fuzzy_match("ab", long_name + "b").has_value());
}

// Over a whole table: what is named as typed, or starts with it, is always
// among the hits, and hits come best first with ties in row order.
TEST(SymbolSearchProperty, HitsHoldEveryExactAndPrefixMatchBestFirstTiesByRow) {
    const auto names = generated_names(1500, 9);
    index::SymbolTable table;
    for (std::uint32_t first = 0; first < names.size(); first += 100) {
        std::string text;
        for (std::uint32_t i = first; i < first + 100; ++i) {
            text += "def " + names[i] + "():\n    pass\n\n";
        }
        table.add_file("src/m" + std::to_string(first / 500) + "/f" + std::to_string(first) + ".py",
                       test::extract("python", text), text);
    }
    ASSERT_EQ(table.size(), names.size());
    const search::SymbolSearch search(table);
    std::mt19937 rng(10);
    for (int i = 0; i < 60; ++i) {
        const auto& name = names[rng() % names.size()];
        const auto norm = search::normalize(name);
        const auto token = i % 3 == 0 ? name : norm.substr(0, 2 + rng() % (norm.size() - 1));
        const auto hits = search.search(token, {.limit = 100000, .focus_path = {}});
        for (std::size_t h = 1; h < hits.size(); ++h) {
            ASSERT_TRUE(hits[h - 1].score > hits[h].score ||
                        (hits[h - 1].score == hits[h].score && hits[h - 1].row < hits[h].row))
                << token << " at " << h;
        }
        const auto want = search::normalize(token);
        for (index::Row r = 0; r < table.size(); ++r) {
            const bool found = std::ranges::find(hits, r, [](const search::Hit& h) {
                                   return h.row;
                               }) != hits.end();
            if (search::normalize(table.name(r)).starts_with(want)) {
                EXPECT_TRUE(found) << token << " misses " << table.name(r) << " row " << r;
            }
        }
        const auto exact = search.exact(token);
        const auto top = search.search(token, {.limit = exact.size(), .focus_path = {}});
        ASSERT_EQ(top.size(), exact.size());
        if (i % 3 == 0) {
            // Same kind, no PageRank, no focus: nothing outranks the name as typed.
            for (const auto& h : top) {
                EXPECT_EQ(search::normalize(table.name(h.row)), want) << token;
            }
        }
    }
}

} // namespace
