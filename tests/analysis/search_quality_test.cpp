// Search quality on a labelled query set: every query in fixtures/search/queries.tsv must
// put its expected symbol in the top 3 for at least 90% of the set (camelCase fragments,
// typos, file.ts:Class.method, questions). Misses are printed: a regression names itself.
#include "analysis/index/symbol_table.hpp"
#include "analysis/rank/pagerank_job.hpp"
#include "analysis/rank/score.hpp"
#include "analysis/search/bm25.hpp"
#include "analysis/search/fuzzy.hpp"
#include "analysis/search/query_parse.hpp"
#include "analysis/search/symbol_search.hpp"
#include "analysis/support/bytes.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <limits>
#include <optional>
#include <random>
#include <sstream>

namespace {

namespace fs = std::filesystem;
using namespace ulsp::analysis;

struct Corpus {
    graph::CodeGraph graph;
    index::SymbolTable table;
};

std::unique_ptr<Corpus> load_corpus() {
    auto c = std::make_unique<Corpus>();
    const auto files = test::read_tree(fs::path(ULSP_ANALYSIS_FIXTURES) / "search" / "corpus");
    test::load(c->graph, files);
    for (const auto& [path, text] : files) {
        const auto id = c->graph.resolver().find(path);
        if (!id) {
            continue;
        }
        const auto& facts = c->graph.resolver().surface(*id);
        std::vector<std::uint64_t> nodes;
        for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
            nodes.push_back(c->graph.materializer().node({*id, d}));
        }
        c->table.add_file(path, facts, text, nodes);
    }
    rank::PageRankJob pr;
    EXPECT_TRUE(pr.update(c->graph));
    pr.apply(c->table);
    return c;
}

struct Labelled {
    std::string query;
    std::string expected;
};

std::vector<Labelled> queries() {
    std::istringstream in(
        test::read_file((fs::path(ULSP_ANALYSIS_FIXTURES) / "search" / "queries.tsv").string()));
    std::vector<Labelled> out;
    for (std::string line; std::getline(in, line);) {
        if (line.empty() || line.starts_with('#')) {
            continue;
        }
        const auto tab = line.find('\t');
        out.push_back({line.substr(0, tab), line.substr(tab + 1)});
    }
    return out;
}

std::string label(const index::SymbolTable& t, index::Row r) {
    return std::string(t.path(r)) + ":" + std::string(t.qualified_name(r));
}

TEST(SearchQuality, LabelledQueriesHitTopThree) {
    const auto corpus = load_corpus();
    const search::SymbolSearch search(corpus->table);
    const auto set = queries();
    ASSERT_GE(set.size(), 30U);
    std::size_t hits = 0;
    for (const auto& q : set) {
        const auto results = search.search(q.query, {.limit = 3, .focus_path = {}});
        bool hit = false;
        std::string got;
        for (const auto& h : results) {
            hit = hit || label(corpus->table, h.row) == q.expected;
            got += "\n    " + label(corpus->table, h.row) + " " + std::to_string(h.score);
        }
        hits += hit ? 1 : 0;
        if (!hit) {
            std::cout << "MISS '" << q.query << "' expected " << q.expected << ", got:" << got
                      << "\n";
        }
    }
    const double rate = static_cast<double>(hits) / static_cast<double>(set.size());
    std::cout << "top-3 hit rate " << hits << "/" << set.size() << " = " << rate << "\n";
    EXPECT_GE(rate, 0.9);
}

bool updating() {
    const char* v = std::getenv(
        "ULSP_UPDATE_GOLDEN"); // NOLINT(concurrency-mt-unsafe): read once, before threads
    return v != nullptr && std::string_view(v) == "1";
}

// The whole ranking: the top ten of every labelled query and of a few short and
// broad ones must equal fixtures/search/golden_top10.tsv (ULSP_UPDATE_GOLDEN=1).
TEST(SearchQuality, TopTenMatchesTheGoldenRanking) {
    const auto corpus = load_corpus();
    const search::SymbolSearch search(corpus->table);
    std::vector<std::string> asked;
    for (const auto& q : queries()) {
        asked.push_back(q.query);
    }
    for (const char* extra : {"s", "se", "get", "config", "handle", "cache", "user", "ses man",
                              "hr", "LC", "test config loader", "src/http/server.ts",
                              "what sends email to the user?", "Sesion", "requst handler"}) {
        asked.emplace_back(extra);
    }
    std::string actual;
    for (const auto& query : asked) {
        actual += query;
        float previous = std::numeric_limits<float>::infinity();
        for (const auto& h : search.search(query, {.limit = 10, .focus_path = {}})) {
            EXPECT_LE(h.score, previous) << query << ": hits are not best first";
            previous = h.score;
            actual += "\t" + label(corpus->table, h.row);
        }
        actual += "\n";
    }
    const auto golden = (fs::path(ULSP_ANALYSIS_FIXTURES) / "search" / "golden_top10.tsv").string();
    if (updating()) {
        std::ofstream(golden, std::ios::binary) << actual;
        return;
    }
    ASSERT_TRUE(fs::exists(golden)) << golden << " missing; run with ULSP_UPDATE_GOLDEN=1";
    EXPECT_EQ(test::read_file(golden), actual)
        << "ranking changed. If intended: ULSP_UPDATE_GOLDEN=1, review the diff.";
}

// Every pattern below against every name in the corpus must score what
// fixtures/search/fuzzy_scores.tsv says (pattern, name, fuzzy, typo; `-`: no match).
TEST(SearchQuality, FuzzyAndTypoScoresMatchTheGolden) {
    const auto corpus = load_corpus();
    auto text = [](std::optional<float> v) {
        char buffer[32];
        std::snprintf(buffer, sizeof buffer, "%.9g", static_cast<double>(v.value_or(0)));
        return v ? std::string(buffer) : std::string("-");
    };
    std::vector<std::array<std::string, 4>> actual;
    for (const char* pattern : {"pc",
                                "parcon",
                                "parseConf",
                                "validPort",
                                "sm",
                                "SessionManger",
                                "hr",
                                "verifyPasword",
                                "LruCahce",
                                "schedular",
                                "http",
                                "req",
                                "handle",
                                "cfg",
                                "lc",
                                "evictOldest",
                                "find_by_email",
                                "s",
                                "se",
                                "config",
                                "Sesion",
                                "requst",
                                "getuser",
                                "load",
                                "rtb",
                                "createSesion",
                                "InvoiceSevice",
                                "ses_man",
                                "HTTPRequest",
                                "e2"}) {
        for (index::Row r = 0; r < corpus->table.size(); ++r) {
            const auto name = corpus->table.name(r);
            const auto fuzzy = search::fuzzy_match(pattern, name);
            const auto typo = search::typo_match(pattern, name);
            if (fuzzy || typo) {
                actual.push_back({pattern, std::string(name), text(fuzzy), text(typo)});
            }
        }
    }
    std::ranges::sort(actual);
    actual.erase(std::ranges::unique(actual).begin(), actual.end());
    const auto golden = (fs::path(ULSP_ANALYSIS_FIXTURES) / "search" / "fuzzy_scores.tsv").string();
    if (updating()) {
        std::ofstream out(golden, std::ios::binary);
        for (const auto& row : actual) {
            out << row[0] << '\t' << row[1] << '\t' << row[2] << '\t' << row[3] << '\n';
        }
        return;
    }
    ASSERT_TRUE(fs::exists(golden)) << golden << " missing; run with ULSP_UPDATE_GOLDEN=1";
    std::istringstream in(test::read_file(golden));
    std::size_t at = 0;
    for (std::string line; std::getline(in, line); ++at) {
        ASSERT_LT(at, actual.size()) << "fewer matches than the golden: " << line;
        std::array<std::string, 4> want;
        std::istringstream fields(line);
        for (auto& field : want) {
            std::getline(fields, field, '\t');
        }
        ASSERT_EQ(actual[at][0] + " ~ " + actual[at][1], want[0] + " ~ " + want[1]);
        for (const std::size_t column : {std::size_t{2}, std::size_t{3}}) {
            ASSERT_EQ(actual[at][column] == "-", want[column] == "-") << line;
            if (want[column] != "-") {
                EXPECT_NEAR(std::stof(actual[at][column]), std::stof(want[column]), 1e-6F) << line;
            }
        }
    }
    EXPECT_EQ(at, actual.size()) << "more matches than the golden";
    EXPECT_GT(at, 100U);
}

// The textbook full-matrix distance typo_match's banded one must agree with.
std::size_t full_matrix_distance(std::string_view a, std::string_view b) {
    a = a.substr(0, 64);
    b = b.substr(0, 64);
    std::vector<std::vector<std::size_t>> d(a.size() + 1, std::vector<std::size_t>(b.size() + 1));
    for (std::size_t i = 0; i <= a.size(); ++i) {
        for (std::size_t j = 0; j <= b.size(); ++j) {
            if (i == 0 || j == 0) {
                d[i][j] = i + j;
                continue;
            }
            d[i][j] = std::min({d[i - 1][j] + 1, d[i][j - 1] + 1,
                                d[i - 1][j - 1] + (a[i - 1] == b[j - 1] ? 0U : 1U)});
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1]) {
                d[i][j] = std::min(d[i][j], d[i - 2][j - 2] + 1);
            }
        }
    }
    return d[a.size()][b.size()];
}

std::optional<float> reference_typo(std::string_view pattern, std::string_view name) {
    const auto p = search::normalize(pattern);
    const auto w = search::normalize(name);
    if (p.size() < 4 || w.empty()) {
        return std::nullopt;
    }
    std::size_t best = full_matrix_distance(p, w);
    for (const auto len : {p.size() - 1, p.size(), p.size() + 1}) {
        if (len < w.size()) {
            best = std::min(best, full_matrix_distance(p, std::string_view(w).substr(0, len)));
        }
    }
    if (best > (p.size() >= 8 ? 2U : 1U)) {
        return std::nullopt;
    }
    const auto pf = static_cast<float>(p.size());
    return 0.8F * (1.0F - static_cast<float>(best) / (pf + 1.0F)) *
           (0.6F + 0.4F * std::min(1.0F, pf / static_cast<float>(w.size())));
}

TEST(SearchQuality, TypoMatchEqualsTheFullMatrixDistance) {
    const auto corpus = load_corpus();
    std::vector<std::string> names;
    for (index::Row r = 0; r < corpus->table.size(); ++r) {
        names.emplace_back(corpus->table.name(r));
    }
    names.push_back(std::string(30, 'a') + "LongGeneratedName" + std::string(30, 'b') + "Tail");
    names.push_back("x" + std::string(63, 'y') + "z");
    std::mt19937 rng(11);
    std::size_t forgiven = 0;
    for (std::size_t n = 0; n < names.size(); ++n) {
        for (int edits = 0; edits < 12; ++edits) {
            // One to three edits of a name, or of its head: drop, swap, replace, insert.
            std::string pattern = names[n].substr(0, edits % 4 == 3 ? 6 : std::string::npos);
            for (int e = 0; e <= edits % 3 && pattern.size() > 2; ++e) {
                const auto at = rng() % (pattern.size() - 1);
                const auto letter = static_cast<char>('a' + rng() % 26);
                const auto edit = rng() % 4;
                if (edit == 0) {
                    pattern.erase(at, 1);
                } else if (edit == 1) {
                    std::swap(pattern[at], pattern[at + 1]);
                } else {
                    pattern.replace(at, edit == 2 ? 1U : 0U, 1, letter); // replace, or insert
                }
            }
            for (const auto& name : {names[n], names[(n + 1) % names.size()]}) {
                const auto want = reference_typo(pattern, name);
                const auto got = search::typo_match(pattern, name);
                ASSERT_EQ(got.has_value(), want.has_value()) << pattern << " ~ " << name;
                if (want) {
                    EXPECT_FLOAT_EQ(*got, *want) << pattern << " ~ " << name;
                    ++forgiven;
                }
            }
        }
    }
    EXPECT_GT(forgiven, 200U);
}

// BM25 by hand, then on the corpus: the best k head every matching row sorted, any k.
TEST(SearchQuality, Bm25ScoresTheFormulaAndKeepsTheBestK) {
    search::Bm25Index tiny;
    tiny.add(0, {.name = "loadConfig", .qualified_name = {}, .path = {}, .doc_head = {}});
    tiny.add(1, {.name = "loadUser", .qualified_name = {}, .path = {}, .doc_head = {}});
    tiny.add(2, {.name = "saveUser", .qualified_name = {}, .path = {}, .doc_head = {}});
    tiny.finish();
    const std::vector<std::string> load{search::stem("load")};
    const std::vector<std::uint32_t> every{0, 1, 2};
    const auto by_hand = tiny.score(load, 10, every);
    // Each name is two words weighted 3: every length is 6, the average too.
    const double idf = std::log(1.0 + (3 - 2 + 0.5) / (2 + 0.5));
    const auto expected = static_cast<float>(idf * 3 * 2.2 / (3 + 1.2 * (1 - 0.75 + 0.75 * 6 / 6)));
    EXPECT_EQ(by_hand.of, (std::vector<float>{expected, expected, 0.0F}));
    ASSERT_EQ(by_hand.best.size(), 2U);
    EXPECT_EQ(by_hand.best[0].row, 1U) << "equal scores: the higher row first";
    EXPECT_EQ(by_hand.best[1].row, 0U);
    EXPECT_EQ(by_hand.max, expected);
    const auto absent = tiny.score(std::vector<std::string>{"zzz"}, 10, every);
    EXPECT_TRUE(absent.best.empty() && absent.max == 0 && absent.of == std::vector<float>(3));
    // A path of 80 segments, 40 distinct: each counts twice, long path or not.
    std::string path;
    for (int i = 0; i < 80; ++i) {
        path +=
            std::string{static_cast<char>('a' + i % 40 / 8), static_cast<char>('a' + i % 8)} + "q/";
    }
    search::Bm25Index wide;
    wide.add(0, {.name = "x", .qualified_name = {}, .path = path + "f.ts", .doc_head = "abq abq"});
    wide.finish();
    const auto twice = wide.score(std::vector<std::string>{"abq"}, 1, {});
    // Twice in the path, twice in the doc; one document, so of average length.
    EXPECT_EQ(twice.max, static_cast<float>(std::log(1.0 + 0.5 / 1.5) * 4 * 2.2 / (4 + 1.2)));

    const auto corpus = load_corpus();
    const auto& table = corpus->table;
    search::Bm25Index index;
    std::vector<std::uint32_t> all;
    for (index::Row r = 0; r < table.size(); ++r) {
        index.add(r, {.name = table.name(r),
                      .qualified_name = table.qualified_name(r),
                      .path = table.path(r),
                      .doc_head = table.doc_head(r)});
        all.push_back(r);
    }
    index.finish();
    for (const auto& query : queries()) {
        const auto terms = search::parse_query(query.query).terms;
        const auto full = index.score(terms, all.size(), all);
        std::vector<search::Bm25Index::Hit> want;
        for (const auto r : all) {
            if (full.of[r] > 0) {
                want.push_back({r, full.of[r]});
            }
        }
        std::ranges::sort(want, [](const auto& a, const auto& b) {
            return a.score != b.score ? a.score > b.score : a.row > b.row;
        });
        ASSERT_EQ(full.best.size(), want.size()) << query.query;
        EXPECT_EQ(full.max, want.empty() ? 0.0F : want.front().score) << query.query;
        for (const std::size_t k : {std::size_t{0}, std::size_t{1}, std::size_t{7}, all.size()}) {
            const auto some = index.score(terms, k, {});
            ASSERT_EQ(some.best.size(), std::min(k, want.size())) << query.query;
            EXPECT_EQ(some.max, full.max) << query.query;
            for (std::size_t i = 0; i < some.best.size(); ++i) {
                EXPECT_EQ(some.best[i].row, want[i].row) << query.query << " at " << i;
                EXPECT_EQ(some.best[i].score, want[i].score) << query.query << " at " << i;
            }
        }
    }
}

// Consumers break PageRank ties by path: indistinguishable nodes must tie exactly.
TEST(SearchQuality, PageRankGivesIndistinguishableNodesIdenticalScores) {
    // Two copies of one shape: a <-> b, c -> b; nodes 0..2 and 3..5.
    rank::Csr csr;
    csr.out_offsets = {0, 1, 2, 3, 4, 5, 6};
    csr.targets = {1, 0, 1, 4, 3, 4};
    csr.weights = {1, 1, 0.5F, 1, 1, 0.5F};
    csr.out_weight = {1, 1, 0.5F, 1, 1, 0.5F};
    const auto r = rank::pagerank(csr, {});
    for (const std::size_t v : {std::size_t{0}, std::size_t{1}, std::size_t{2}}) {
        EXPECT_EQ(r[v], r[v + 3]) << v;
    }
    EXPECT_GT(r[1], r[0]);
    EXPECT_GT(r[0], r[2]);
    EXPECT_NEAR(r[0] + r[1] + r[2], 0.5, 1e-9);
}

// Search drops candidates on this ceiling: it must hold for every kind and path.
TEST(SearchQuality, NoScoreExceedsItsCeiling) {
    std::mt19937 rng(12);
    std::uniform_real_distribution<float> unit(0.0F, 1.0F);
    for (int i = 0; i < 20000; ++i) {
        rank::Features f;
        f.name = i % 7 == 0 ? 0.0F : unit(rng);
        f.bm25 = i % 3 == 0 ? 0.0F : unit(rng);
        f.symbol_count = static_cast<std::uint32_t>(1 + rng() % 1000000);
        f.pagerank = i % 5 == 0 ? 0.0F : unit(rng) * unit(rng) * unit(rng);
        f.proximity = std::array{1.0F, 1.25F, 1.5F}.at(rng() % 3);
        f.kind = static_cast<graph::NodeKind>(rng() % 21);
        f.provenance = static_cast<graph::Provenance>(rng() % 4);
        f.deprioritized = rng() % 2 == 0;
        EXPECT_LE(rank::score(f), rank::score_ceiling(f.name, f.bm25, f.pagerank, f.symbol_count,
                                                      f.proximity > 1.0F))
            << i;
    }
}

// Asking for fewer hits never changes which come first.
TEST(SearchQuality, ASmallerLimitIsAPrefixOfALargerOne) {
    const auto corpus = load_corpus();
    const search::SymbolSearch search(corpus->table);
    for (const auto& q : queries()) {
        const auto all = search.search(q.query, {.limit = 1000, .focus_path = {}});
        for (const std::size_t limit : {std::size_t{1}, std::size_t{3}, std::size_t{10}}) {
            const auto some = search.search(q.query, {.limit = limit, .focus_path = {}});
            ASSERT_EQ(some.size(), std::min(limit, all.size())) << q.query;
            for (std::size_t i = 0; i < some.size(); ++i) {
                EXPECT_EQ(some[i].row, all[i].row) << q.query << " at " << i;
                EXPECT_EQ(some[i].score, all[i].score) << q.query << " at " << i;
            }
        }
    }
    EXPECT_TRUE(search.search("config", {.limit = 0, .focus_path = {}}).empty());
}

TEST(SearchQuality, IdenticalIndexesGiveIdenticalResults) {
    const auto a = load_corpus();
    const auto b = load_corpus();
    const search::SymbolSearch sa(a->table);
    const search::SymbolSearch sb(b->table);
    for (const auto& q : queries()) {
        const auto ra = sa.search(q.query);
        const auto rb = sb.search(q.query);
        ASSERT_EQ(ra.size(), rb.size()) << q.query;
        for (std::size_t i = 0; i < ra.size(); ++i) {
            EXPECT_EQ(ra[i].row, rb[i].row) << q.query;
            EXPECT_EQ(ra[i].score, rb[i].score) << q.query;
        }
    }
}

// A saved index answers as the built one, saves back the same, refuses cuts, stays compact.
TEST(SearchQuality, ASavedIndexAnswersAsTheBuiltOne) {
    const auto corpus = load_corpus();
    const search::SymbolSearch built(corpus->table);
    const std::string saved = built.save();
    const search::SymbolSearch loaded(corpus->table, saved);
    EXPECT_EQ(loaded.save(), saved);
    for (const auto& q : queries()) {
        const auto want = built.search(q.query);
        const auto got = loaded.search(q.query);
        ASSERT_EQ(got.size(), want.size()) << q.query;
        for (std::size_t i = 0; i < want.size(); ++i) {
            EXPECT_EQ(got[i].row, want[i].row) << q.query;
            EXPECT_EQ(got[i].score, want[i].score) << q.query;
        }
    }
    std::printf("measured: %zu bytes for %zu rows\n", saved.size(), corpus->table.size());
    EXPECT_LT(saved.size(), 5'650U);
    for (std::size_t cut = 0; cut < saved.size(); cut += 13) {
        EXPECT_THROW(search::SymbolSearch(corpus->table, std::string_view(saved).substr(0, cut)),
                     ulsp::core::InvariantError)
            << cut;
    }
}

TEST(SearchQuality, ACompactSearchIndexCannotClaimMoreBm25RowsThanTheTable) {
    const auto corpus = load_corpus();
    BytesOut out;
    out.pod(static_cast<std::uint64_t>(corpus->table.size()));
    out.varint(0); // trigram tokens
    out.varint(0); // prefix entries
    out.varint(0); // BM25 terms
    out.varint(corpus->table.size() + 1);
    out.varint(0); // BM25 documents
    EXPECT_THROW(search::SymbolSearch(corpus->table, out.take()), ulsp::core::InvariantError);
}

TEST(SearchQuality, FocusPathRanksTheNeighbourhoodFirst) {
    const auto corpus = load_corpus();
    const search::SymbolSearch search(corpus->table);
    const auto near = search.search("handle", {.limit = 3, .focus_path = "src/http/server.ts"});
    ASSERT_FALSE(near.empty());
    EXPECT_EQ(label(corpus->table, near.front().row),
              "src/http/server.ts:HttpServer.handleRequest");
}

} // namespace
