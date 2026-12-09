// Search quality on a labelled query set: every query in
// fixtures/search/queries.tsv must put its expected symbol in the top 3 for at
// least 90% of the set (camelCase fragments, typos, file.ts:Class.method,
// natural-language questions). Misses are printed so a regression names itself.
#include "analysis/index/symbol_table.hpp"
#include "analysis/rank/pagerank_job.hpp"
#include "analysis/search/symbol_search.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <iostream>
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

TEST(SearchQuality, FocusPathRanksTheNeighbourhoodFirst) {
    const auto corpus = load_corpus();
    const search::SymbolSearch search(corpus->table);
    const auto near = search.search("handle", {.limit = 3, .focus_path = "src/http/server.ts"});
    ASSERT_FALSE(near.empty());
    EXPECT_EQ(label(corpus->table, near.front().row),
              "src/http/server.ts:HttpServer.handleRequest");
}

} // namespace
