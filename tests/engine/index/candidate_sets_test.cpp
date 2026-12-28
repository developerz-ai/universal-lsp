// Candidate edges in a checkpoint: each distinct set once, in VIEW
// (engine/index/candidate_sets.hpp) and in RESOLVE, every edge back as it was, and
// nothing read past the end or allocated past the file's size, whatever the bytes say.
#include "engine/cache/byte_codec.hpp"
#include "engine/cache/cold_block.hpp"
#include "engine/cache/resolve_codec.hpp"
#include "engine/index/query_graph.hpp"
#include "resolutions.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <random>
#include <span>
#include <string>
#include <tuple>
#include <vector>

namespace ulsp::test {
namespace {

using analysis::graph::EdgeKind;
using analysis::graph::Provenance;
using indexer::EdgeSide;
using indexer::in_side;
using indexer::out_side;
using indexer::QueryEdge;
using indexer::QueryGraph;

/// A graph as a commit builds it: both directions, each in the graph's order.
QueryGraph graph_of(std::uint32_t nodes, std::vector<std::tuple<std::uint32_t, QueryEdge>> edges) {
    QueryGraph g;
    // Descending ids: the graph's order is by id, and not a dense index's.
    for (std::uint32_t v = 0; v < nodes; ++v) {
        EXPECT_EQ(g.place(1000 - v, {0, v}), v);
    }
    std::array<std::map<std::uint32_t, std::vector<QueryEdge>>, 2> lists;
    for (auto [from, edge] : edges) {
        lists[out_side][from].push_back(edge);
        std::swap(from, edge.node);
        lists[in_side][from].push_back(edge);
    }
    for (const EdgeSide side : {out_side, in_side}) {
        auto block = std::make_shared<indexer::EdgeBlock>();
        std::map<std::uint32_t, QueryGraph::Adj> rows;
        for (auto& [node, list] : lists[side]) {
            std::ranges::sort(list, {}, [&](const QueryEdge& e) {
                return std::tuple{g.id(e.node), e.kind, e.provenance, e.candidates};
            });
            rows[node] = {side, static_cast<std::uint32_t>(block->owned.size()),
                          static_cast<std::uint32_t>(list.size())};
            block->owned.insert(block->owned.end(), list.begin(), list.end());
        }
        block->records = indexer::EdgeRecords(block->owned);
        g.add_block(block);
        for (const auto& [node, adj] : rows) {
            const auto& edges_of = lists[side].at(node);
            side == out_side ? g.set_out(node, adj, edges_of) : g.set_in(node, adj, edges_of);
        }
    }
    return g;
}

QueryEdge candidate(std::uint32_t to, std::uint16_t of, EdgeKind kind = EdgeKind::calls_candidate) {
    return {to, of, kind, Provenance::heuristic};
}

/// What sample()'s nodes are called: 8 to 11 one name, 12 and 13 another.
constexpr std::array<std::uint32_t, 14> names{1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3};

/// Eight callers of one name with four definitions, one of which also calls another name
/// with four, writes to two fields it cannot tell apart, and calls one function for certain.
QueryGraph sample() {
    std::vector<std::tuple<std::uint32_t, QueryEdge>> edges;
    for (std::uint32_t from = 0; from < 8; ++from) {
        for (std::uint32_t to = 8; to < 12; ++to) {
            edges.emplace_back(from, candidate(to, 4));
        }
    }
    edges.emplace_back(3, candidate(12, 4));
    edges.emplace_back(3, candidate(13, 4));
    edges.emplace_back(3, candidate(9, 2, EdgeKind::writes_candidate));
    edges.emplace_back(3, candidate(10, 2, EdgeKind::writes_candidate));
    edges.emplace_back(3, QueryEdge{11, 0, EdgeKind::calls, Provenance::resolved});
    edges.emplace_back(12, QueryEdge{8, 0, EdgeKind::contains, Provenance::resolved});
    return graph_of(14, std::move(edges));
}

/// What packed() wrote, as adopt() reads it. The packed value owns the bytes.
QueryGraph::Columns columns_of(const QueryGraph& g, const QueryGraph::Packed& p) {
    return {.ids = g.ids(),
            .stands_for = g.stands_for(),
            .row_file = g.row_file(),
            .out = p.offsets[out_side],
            .in = p.offsets[in_side],
            .records = {indexer::EdgeRecords::adopt(p.records[out_side]),
                        indexer::EdgeRecords::adopt(p.records[in_side])},
            .sets = {.rows = p.sets.rows,
                     .members = {indexer::EdgeRecords::adopt(p.sets.members[out_side]),
                                 indexer::EdgeRecords::adopt(p.sets.members[in_side])}}};
}

QueryGraph adopted(const QueryGraph& g, const QueryGraph::Packed& p) {
    return QueryGraph::adopt(columns_of(g, p), {});
}

TEST(EngineCandidateSets, AStoredGraphHasEveryEdgeInItsPlace) {
    const QueryGraph g = sample();
    const auto packed = g.packed(names);
    const QueryGraph read = adopted(g, packed);
    ASSERT_EQ(read.size(), g.size());
    EXPECT_EQ(read.edge_count(), g.edge_count());
    for (std::uint32_t v = 0; v < g.size(); ++v) {
        EXPECT_EQ(read.out(v).size(), g.out(v).size()) << v;
        EXPECT_TRUE(std::ranges::equal(read.out(v), g.out(v))) << v;
        EXPECT_TRUE(std::ranges::equal(read.in(v), g.in(v))) << v;
    }
    // Packed again, from the mapped sets: the same bytes, so a checkpoint keeps its chunks.
    const auto again = read.packed(names);
    EXPECT_EQ(again.records, packed.records);
    EXPECT_EQ(again.sets.members, packed.sets.members);
}

/// `edges` as `g` has them, which a commit put there: each node's list of either side is as
/// graph_of() makes it, but for those that are what they were.
void change(QueryGraph& g, const QueryGraph& now) {
    for (const EdgeSide side : {out_side, in_side}) {
        const auto of = [&](const QueryGraph& in, std::uint32_t v) {
            const auto edges = side == out_side ? in.out(v) : in.in(v);
            return std::vector<QueryEdge>(edges.begin(), edges.end());
        };
        auto block = std::make_shared<indexer::EdgeBlock>();
        const auto id = g.add_block(nullptr);
        std::map<std::uint32_t, std::vector<QueryEdge>> changed;
        for (std::uint32_t v = 0; v < g.size(); ++v) {
            if (auto edges = of(now, v); edges != of(g, v)) {
                changed.emplace(v, std::move(edges));
            }
        }
        for (const auto& [v, edges] : changed) {
            const QueryGraph::Adj adj{id, static_cast<std::uint32_t>(block->owned.size()),
                                      static_cast<std::uint32_t>(edges.size())};
            block->owned.insert(block->owned.end(), edges.begin(), edges.end());
            side == out_side ? g.set_out(v, adj, edges) : g.set_in(v, adj, edges);
        }
        block->records = indexer::EdgeRecords(block->owned);
        g.set_block(id, std::move(block));
    }
}

// A checkpoint copies what no commit touched since the last one, and has to come to what it
// would have written of the whole graph: every edge, and each set once, with no dead one.
TEST(EngineCandidateSets, AChangedGraphIsPackedAsIfItWereNew) {
    std::mt19937 random(20261225); // NOLINT(cert-msc32-c,cert-msc51-cpp): the same every run
    const auto below = [&](std::uint32_t n) { return static_cast<std::uint32_t>(random() % n); };
    constexpr std::uint32_t nodes = 40;
    std::vector<std::uint32_t> called(nodes);
    for (std::uint32_t v = 0; v < nodes; ++v) {
        called[v] = v % 7;
    }
    using Edges = std::vector<std::tuple<std::uint32_t, QueryEdge>>;
    std::map<std::uint32_t, Edges> of; // by source
    const auto new_edges = [&](std::uint32_t from) {
        Edges edges;
        for (std::uint32_t name = 0; name < 7; ++name) {
            if (below(3) == 0) { // the same few sets again and again
                const std::uint32_t first = name + 7 * below(2);
                const auto count = static_cast<std::uint16_t>(2 + below(2));
                for (std::uint32_t t = 0; t < count; ++t) {
                    edges.emplace_back(from, candidate(first + 7 * t, count));
                }
            }
        }
        if (below(2) == 0) {
            edges.emplace_back(from,
                               QueryEdge{below(nodes), 0, EdgeKind::calls, Provenance::resolved});
        }
        return edges;
    };
    const auto whole = [&] {
        Edges all;
        for (const auto& [from, edges] : of) {
            all.insert(all.end(), edges.begin(), edges.end());
        }
        return graph_of(nodes, std::move(all));
    };
    for (std::uint32_t v = 0; v < nodes; ++v) {
        of[v] = new_edges(v);
    }
    auto packed = whole().packed(called);
    for (int round = 0; round < 300; ++round) {
        QueryGraph g = adopted(whole(), packed);
        for (std::uint32_t n = 0; n < 1 + below(5); ++n) {
            const auto v = below(nodes);
            of[v] = below(4) == 0 ? Edges{} : new_edges(v);
        }
        const QueryGraph now = whole();
        change(g, now);
        auto again = g.packed(called);
        const QueryGraph read = adopted(now, again);
        for (std::uint32_t v = 0; v < nodes; ++v) {
            ASSERT_TRUE(std::ranges::equal(read.out(v), now.out(v))) << round << ": out of " << v;
            ASSERT_TRUE(std::ranges::equal(read.in(v), now.in(v))) << round << ": into " << v;
        }
        const auto fresh = now.packed(called);
        ASSERT_EQ(again.sets.rows.size(), fresh.sets.rows.size()) << round;
        ASSERT_EQ(again.records[out_side].size(), fresh.records[out_side].size()) << round;
        ASSERT_EQ(again.sets.members[in_side].size(), fresh.sets.members[in_side].size()) << round;
        packed = std::move(again);
    }
}

TEST(EngineCandidateSets, ASetIsStoredOnceHoweverManyUseIt) {
    const auto packed = sample().packed(names);
    ASSERT_EQ(packed.sets.rows.size(), 1U + 3U) << "one row ends the last of three sets";
    const auto targets = indexer::EdgeRecords::adopt(packed.sets.members[out_side]);
    const auto sources = indexer::EdgeRecords::adopt(packed.sets.members[in_side]);
    EXPECT_EQ(targets.size(), 4U + 2U + 2U);
    EXPECT_EQ(sources.size(), 8U + 1U + 1U);
    // 36 candidate edges are ten names of a set; two edges are certain.
    EXPECT_EQ(indexer::EdgeRecords::adopt(packed.records[out_side]).size(), 10U + 2U);
    EXPECT_THROW((void)indexer::EdgeRecords::pack(std::array{candidate(1, 2)}),
                 core::InvariantError);
}

// The two columns ref() reads. A cache whose numbers point past them is refused when it is
// opened: read, it would be another file's symbol.
TEST(EngineCandidateSets, ANodeStandsForAFileOrARow) {
    QueryGraph g;
    const auto file = g.place(1, {.file = 7});
    const auto symbol = g.place(2, {.file = 7, .row = 0});
    EXPECT_EQ(g.ref(file).file, 7U);
    EXPECT_EQ(g.ref(file).row, indexer::kNoIndex);
    EXPECT_EQ(g.ref(symbol).file, 7U);
    EXPECT_EQ(g.ref(symbol).row, 0U);
    g.set_ref(symbol, {.file = 9, .row = 0});
    EXPECT_EQ(g.ref(symbol).file, 9U);
    EXPECT_EQ(g.ref(file).file, 7U);
    EXPECT_THROW(g.set_ref(symbol, {}), core::InvariantError) << "a live node is something";
    EXPECT_THROW(g.set_ref(symbol, {.file = 1, .row = std::uint32_t{1} << 31U}),
                 core::InvariantError);
    const auto packed = g.packed(std::vector<std::uint32_t>(2));
    auto columns = columns_of(g, packed);
    EXPECT_EQ(QueryGraph::adopt(columns, {}).ref(symbol).file, 9U);
    columns.row_file = {};
    EXPECT_THROW((void)QueryGraph::adopt(columns, {}), core::InvariantError);
    g.remove(symbol);
    EXPECT_EQ(g.ref(symbol).file, indexer::kNoIndex);
}

// An id takes four bytes in the cache. One that needs more would name another node there.
TEST(EngineCandidateSets, ANodeIdThatDoesNotFitIsRefused) {
    QueryGraph g;
    constexpr std::uint64_t past = std::uint64_t{std::numeric_limits<std::uint32_t>::max()} + 1;
    EXPECT_THROW((void)g.place(past, {0, 0}), core::InvariantError);
    EXPECT_THROW((void)g.place(past + 7, {0, 0}), core::InvariantError) << "not node 7";
    EXPECT_EQ(g.size(), 0U);
}

// An edit takes a mapped node's edges away and gives it others: the count of edges and
// what compaction would reclaim are of edges, not of the records that named their sets.
TEST(EngineCandidateSets, AMappedGraphCountsTheEdgesAnEditReplaces) {
    const QueryGraph g = sample();
    const auto packed = g.packed(names);
    QueryGraph read = adopted(g, packed);
    const auto before = read.edge_count();
    const auto had = read.out(3).size();
    ASSERT_EQ(had, 9U);
    read.set_out(3, {}, {});
    EXPECT_EQ(read.edge_count(), before - had);
    EXPECT_EQ(read.garbage_edges(), had);
    EXPECT_TRUE(read.out(3).empty());
    EXPECT_EQ(read.out(4).size(), 4U) << "the set stays for whoever else is in it";
}

/// A mutation is refused (false), or it is a graph that can be read: every edge ends at a
/// live node, and no node has more of them than the file has bytes.
bool sound(const QueryGraph& g, const QueryGraph::Packed& p, const std::string& what) {
    QueryGraph read;
    try {
        read = adopted(g, p);
    } catch (const core::InvariantError&) {
        return false;
    }
    const std::size_t most = p.records[0].size() + p.sets.members[0].size() + p.records[1].size() +
                             p.sets.members[1].size();
    std::array<std::size_t, 2> edges{};
    for (std::uint32_t v = 0; v < read.size(); ++v) {
        for (const EdgeSide side : {out_side, in_side}) {
            const auto of = side == out_side ? read.out(v) : read.in(v);
            EXPECT_LE(of.size(), most) << what;
            edges[side] += of.size();
            for (const QueryEdge& e : of) {
                EXPECT_TRUE(e.node < read.size() && read.live(e.node)) << what;
                EXPECT_LE(e.kind, analysis::graph::kLastEdgeKind) << what;
            }
        }
    }
    EXPECT_EQ(edges[out_side], read.edge_count()) << what;
    EXPECT_EQ(edges[in_side], read.edge_count()) << what;
    return true;
}

template <class T>
std::span<char> bytes_of(std::vector<T>& v) {
    return {reinterpret_cast<char*>(v.data()), v.size() * sizeof(T)};
}

/// Everything adopt() reads but ids and refs, which are not this code's.
std::vector<std::span<char>> parts_of(QueryGraph::Packed& p) {
    std::vector<std::span<char>> parts{bytes_of(p.sets.rows)};
    for (const EdgeSide side : {out_side, in_side}) {
        parts.emplace_back(p.records[side]);
        parts.emplace_back(p.sets.members[side]);
        parts.push_back(bytes_of(p.offsets[side]));
    }
    return parts;
}

TEST(EngineCandidateSets, NoChangedByteIsReadPastTheEnd) {
    const QueryGraph g = sample();
    const auto packed = g.packed(names);
    std::array<std::size_t, 2> seen{}; // refused, sound
    auto whole = packed;
    const auto parts = parts_of(whole);
    for (std::size_t part = 0; part < parts.size(); ++part) {
        for (std::size_t at = 0; at < parts[part].size(); ++at) {
            for (const char mask : {'\x01', '\x80', '\xff'}) {
                parts[part][at] = static_cast<char>(parts[part][at] ^ mask);
                ++seen[sound(g, whole,
                             "part " + std::to_string(part) + " byte " + std::to_string(at))
                           ? 1
                           : 0];
                parts[part][at] = static_cast<char>(parts[part][at] ^ mask);
            }
        }
    }
    // Several at once, which can agree with each other where one cannot.
    std::mt19937 random(20261222); // NOLINT(cert-msc32-c,cert-msc51-cpp): the same every run
    for (int trial = 0; trial < 4000; ++trial) {
        auto changed = packed;
        const auto of = parts_of(changed);
        for (int n = 0; n < 3; ++n) {
            const auto& part = of[random() % of.size()];
            part[random() % part.size()] = static_cast<char>(random() % 8);
        }
        ++seen[sound(g, changed, "trial " + std::to_string(trial)) ? 1 : 0];
    }
    EXPECT_GT(seen[0], 1000U);
    EXPECT_GT(seen[1], 0U) << "an edge's kind may be any other";
}

TEST(EngineCandidateSets, WhatTheSectionsSayOfEachOtherHasToAgree) {
    const QueryGraph g = sample();
    const auto refused = [&](auto change, const char* problem) {
        auto p = g.packed(names);
        change(p);
        try {
            (void)adopted(g, p);
            ADD_FAILURE() << "adopted: " << problem;
        } catch (const core::InvariantError& e) {
            EXPECT_NE(e.problem().find(problem), std::string::npos) << e.problem();
        }
    };
    using Packed = QueryGraph::Packed;
    refused([](Packed& p) { p.sets.rows.clear(); }, "is missing");
    refused([](Packed& p) { p.sets.rows.pop_back(); }, "do not cover their members");
    refused([](Packed& p) { p.sets.rows[1].first[out_side] = 0; }, "begins after the next one");
    refused([](Packed& p) { p.sets.rows[0].candidates = 0x10000; }, "counts 65536 candidates");
    // A node that names a set twice would make a small file any number of edges.
    const auto records = [](std::vector<QueryEdge> of) { return indexer::EdgeRecords::pack(of); };
    const auto named = [](std::uint32_t set) {
        return QueryEdge{.node = set, .kind = indexer::EdgeRecords::names_set};
    };
    const auto rewrite = [&](Packed& p, std::vector<QueryEdge> first_nodes) {
        std::vector<QueryEdge> all;
        for (const QueryEdge e : indexer::EdgeRecords::adopt(p.records[out_side])) {
            all.push_back(e);
        }
        std::ranges::copy(first_nodes, all.begin());
        p.records[out_side] = records(all);
    };
    refused(
        [&](Packed& p) {
            p.offsets[out_side][1] = 2; // node 0 has the first two records
            rewrite(p, {named(0), named(0)});
        },
        "or twice");
    refused([&](Packed& p) { rewrite(p, {named(3)}); }, "names candidate set 3 of 3");
    refused([&](Packed& p) { rewrite(p, {named(1)}); }, "nodes that name it");
    refused(
        [&](Packed& p) {
            p.offsets[out_side][1] = 2;
            rewrite(p, {named(0), QueryEdge{1, 0, EdgeKind::calls}});
        },
        "has an edge after its candidate sets");
}

// ---- RESOLVE

std::vector<analysis::resolve::FileResolution> resolutions() {
    using analysis::extract::kNone;
    std::vector<analysis::resolve::FileResolution> files(3);
    const auto calls = [](std::uint32_t from, analysis::resolve::SymRef to, std::uint16_t of) {
        return analysis::resolve::ResolvedEdge{from, to, EdgeKind::calls_candidate,
                                               Provenance::heuristic, of};
    };
    for (std::uint32_t f = 0; f < 3; ++f) {
        for (const std::uint32_t from : {0U, 1U, 7U, kNone}) {
            files[f].edges.push_back(calls(from, {0, 4}, 3));
            files[f].edges.push_back(calls(from, {1, 2}, 3));
            files[f].edges.push_back(calls(from, {1, kNone}, 3));
        }
        files[f].edges.insert(files[f].edges.begin() + 1,
                              {0, {0, 9}, EdgeKind::reads, Provenance::resolved});
        files[f].consulted = {"status_code"};
    }
    files[2].edges.push_back(calls(kNone, {2, 5}, 2));
    files[2].edges.push_back(calls(kNone, {2, 6}, 2));
    return files;
}

TEST(EngineCandidateSets, ResolutionsShareTheirSetsAndComeBackInOrder) {
    const auto files = resolutions();
    EXPECT_EQ(decode_resolutions(cache::encode_resolutions(files)), files);
    // Fifty users more: a source and a number each, not the 34 targets again.
    const auto users = [](std::uint32_t n) {
        analysis::resolve::FileResolution file;
        for (std::uint32_t from = 0; from < n; ++from) {
            for (std::uint32_t to = 0; to < 34; ++to) {
                file.edges.push_back({from,
                                      {0, 100 + to * 37},
                                      EdgeKind::reads_candidate,
                                      Provenance::heuristic,
                                      34});
            }
        }
        std::string scratch;
        const auto bytes = cache::encode_resolutions(std::array{file});
        return cache::decode_cold_block(bytes, scratch).size();
    };
    EXPECT_LE(users(51) - users(1), 50U * 2U);
}

TEST(EngineCandidateSets, ASetPastItsLimitIsSeveral) {
    analysis::resolve::FileResolution file;
    for (std::uint32_t to = 0; to < 2500; ++to) {
        file.edges.push_back({1, {0, to}, EdgeKind::reads_candidate, Provenance::heuristic, 32});
    }
    const std::vector files{file};
    EXPECT_EQ(decode_resolutions(cache::encode_resolutions(files)), files);
}

TEST(EngineCandidateSets, NoChangedByteOfResolutionsIsReadPastTheEnd) {
    std::string scratch;
    const auto block = cache::encode_resolutions(resolutions());
    const std::string plain(cache::decode_cold_block(block, scratch));
    std::array<std::size_t, 2> seen{}; // refused, decoded
    const auto decode = [&](const std::string& changed, const std::string& what) {
        try {
            const std::string tag(1, '\0'); // of a block that is not compressed
            const auto files = decode_resolutions(tag + changed);
            ++seen[1];
            for (const auto& file : files) {
                EXPECT_LE(file.edges.size(), 1024 * changed.size()) << what;
                for (const auto& edge : file.edges) {
                    EXPECT_LT(edge.to.file, files.size()) << what;
                    EXPECT_LE(edge.kind, analysis::graph::kLastEdgeKind) << what;
                }
            }
        } catch (const cache::CacheRejected&) {
            ++seen[0];
        }
    };
    for (std::size_t at = 0; at < plain.size(); ++at) {
        for (const char mask : {'\x01', '\x02', '\x40', '\x80', '\xff'}) {
            auto changed = plain;
            changed[at] = static_cast<char>(changed[at] ^ mask);
            decode(changed, "byte " + std::to_string(at));
        }
    }
    std::mt19937 random(20261222); // NOLINT(cert-msc32-c,cert-msc51-cpp): the same every run
    for (int trial = 0; trial < 4000; ++trial) {
        auto changed = plain;
        for (int n = 0; n < 3; ++n) {
            changed[random() % changed.size()] = static_cast<char>(random() % 8);
        }
        decode(changed, "trial " + std::to_string(trial));
    }
    EXPECT_GT(seen[0], 1000U);
    EXPECT_GT(seen[1], 0U) << "a definition's number may be any";
}

} // namespace
} // namespace ulsp::test
