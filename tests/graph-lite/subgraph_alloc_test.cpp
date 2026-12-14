// What the filtered copy under every whole-graph algorithm asks of the
// allocator (src/subgraph.cpp): room near what it ends up holding, and never a
// refusal while a copy of exactly that size would be granted. Its own binary:
// alloc_probe.hpp overrides operator new process-wide.
#include "alloc_probe.hpp"
#include "filter.hpp"
#include "store.hpp"
#include "subgraph.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using graph_lite_test::AllocProbe;
using namespace graph_lite::internal;

constexpr uint32_t kNodes = 1000;
constexpr uint32_t kEdges = 40000;

// Every node's tag is its index % 10, so a filter of k node tags admits k tenths
// of them; node 0 is also tag 100, alone. Edge tags are 0..3. `hub`: every edge
// touches node 0, half of them leaving it. Pending: some edges removed and some
// added since the last compaction. LateId: one of those took an id below others'.
enum class State : uint8_t { Compacted, Pending, LateId };

Store make_store(bool hub, State state) {
    Store store;
    graph_lite_id id = 0;
    for (uint32_t n = 0; n < kNodes; ++n)
        EXPECT_EQ(store.node_add(n == 0 ? 100 : n % 10, &id), GRAPH_LITE_OK);
    const auto add = [&](uint32_t e) {
        const uint32_t far = 1 + static_cast<uint32_t>(uint64_t{e} * 7919 % (kNodes - 1));
        const uint32_t near = hub ? 0 : static_cast<uint32_t>(uint64_t{e} * 104729 / 7 % kNodes);
        EXPECT_EQ(store.edge_add(e % 2 == 0 ? near : far, e % 2 == 0 ? far : near, e / 2 % 4, &id),
                  GRAPH_LITE_OK);
    };
    for (uint32_t e = 0; e < kEdges; ++e)
        add(e);
    store.adopt(store.build_compaction());
    if (state != State::Compacted) {
        for (uint32_t edge = 0; edge < kEdges / 10; ++edge) {
            store.prepare_edge_remove(edge * 3);
            store.commit_edge_remove(edge * 3);
        }
        for (uint32_t e = 0; e < kEdges / 20; ++e)
            add(e * 11);
    }
    if (state == State::LateId) {
        const graph_lite_id late = id + 1;
        store.reserve_ids(0, late + 1);
        add(0);
        const std::vector<uint32_t> ends{0, 1};
        store.prepare_slots({}, {&late, 1}, ends);
        store.slot_edge(late, 0, 1, store.find_edge_tag(1));
        EXPECT_FALSE(store.edges_in_id_order());
    }
    return store;
}

size_t admitted_edges(const Store& store, const CompiledFilter& filter) {
    size_t count = 0;
    for (uint32_t edge = 0; edge < store.edge_slots(); ++edge)
        count += store.edge_live(edge) && filter.admits_edge(store, edge) &&
                 filter.admits_node(store, store.edge_from(edge)) &&
                 filter.admits_node(store, store.edge_to(edge));
    return count;
}

struct Case {
    std::string name;
    graph_lite_filter filter;
};

std::vector<Case> cases() {
    const std::vector<std::pair<std::string, std::vector<uint64_t>>> nodes{
        {"all nodes", {}}, {"one node", {100}},      {"no node", {77}},
        {"10%", {1}},      {"50%", {1, 2, 3, 4, 5}}, {"90%", {1, 2, 3, 4, 5, 6, 7, 8, 9}}};
    const std::vector<std::pair<std::string, std::vector<uint64_t>>> edges{
        {"all edges", {}}, {"one tag", {1}}, {"three tags", {0, 1, 3}}, {"unknown tag", {55}}};
    std::vector<Case> all;
    for (const auto& [node_name, node_tags] : nodes)
        for (const auto& [edge_name, edge_tags] : edges)
            all.push_back({node_name + ", " + edge_name, {node_tags, edge_tags}});
    return all;
}

template <typename Check>
void for_each_case(Check check) {
    for (const bool hub : {false, true})
        for (const State state : {State::Compacted, State::Pending, State::LateId}) {
            const Store store = make_store(hub, state);
            for (const Case& c : cases()) {
                SCOPED_TRACE(c.name + (hub ? ", hub" : "") +
                             (state == State::Compacted ? ""
                              : state == State::Pending ? ", pending"
                                                        : ", late id"));
                check(store, CompiledFilter(store, &c.filter));
            }
        }
}

// A vector that grows as it fills ends with at most twice its contents, so room
// beyond that was asked for on a guess: a filter that keeps nothing of a busy
// node must not cost that node's every edge.
TEST(GraphLiteSubgraphAlloc, RoomIsNearWhatTheCopyHolds) {
    for_each_case([](const Store& store, const CompiledFilter& filter) {
        const size_t exact = admitted_edges(store, filter);
        Subgraph graph = admitted_nodes(store, filter);
        with_out_edges(store, filter, graph);
        with_in_edges(store, filter, graph);
        EXPECT_EQ(graph.dense.capacity(), graph.dense.size());
        EXPECT_EQ(graph.ids.capacity(), graph.ids.size());
        ASSERT_EQ(graph.out_nbr.size(), exact);
        ASSERT_EQ(graph.in_nbr.size(), exact);
        EXPECT_LE(graph.out_nbr.capacity(), 2 * exact + 8);
        EXPECT_EQ(graph.in_nbr.capacity(), exact) << "known by then";
        Subgraph reverse = admitted_nodes(store, filter);
        with_in_edges(store, filter, reverse);
        EXPECT_LE(reverse.in_nbr.capacity(), 2 * exact + 8);
    });
}

// Whatever is reserved or grown on the way, the copy is refused only when its
// exact size is: no single request above that is ever needed.
TEST(GraphLiteSubgraphAlloc, CopySucceedsWhereItsExactSizeFits) {
    for_each_case([](const Store& store, const CompiledFilter& filter) {
        Subgraph expected = admitted_nodes(store, filter);
        with_out_edges(store, filter, expected);
        with_in_edges(store, filter, expected);
        const size_t lists = expected.out_nbr.size() * sizeof(uint32_t);
        const size_t offsets = (size_t{expected.size()} + 1) * sizeof(uint32_t);
        Subgraph out = admitted_nodes(store, filter);
        Subgraph in = admitted_nodes(store, filter);
        {
            const AllocProbe::Ceiling ceiling(std::max(lists, offsets));
            ASSERT_NO_THROW(with_out_edges(store, filter, out));
            ASSERT_NO_THROW(with_in_edges(store, filter, in));
        }
        EXPECT_EQ(out.out_off, expected.out_off);
        EXPECT_EQ(out.out_nbr, expected.out_nbr);
        EXPECT_EQ(in.in_off, expected.in_off);
        EXPECT_EQ(in.in_nbr, expected.in_nbr);
        if (lists <= offsets + 2 * AllocProbe::kBlockOverhead)
            return;
        Subgraph refused = admitted_nodes(store, filter);
        const AllocProbe::Ceiling ceiling(lists - AllocProbe::kBlockOverhead - 1);
        EXPECT_THROW(with_out_edges(store, filter, refused), std::bad_alloc);
    });
}

// Filling a direction again replaces it.
TEST(GraphLiteSubgraphAlloc, CopyingTwiceIsCopyingOnce) {
    for_each_case([](const Store& store, const CompiledFilter& filter) {
        Subgraph once = admitted_nodes(store, filter);
        with_out_edges(store, filter, once);
        with_in_edges(store, filter, once);
        Subgraph twice = once;
        with_out_edges(store, filter, twice);
        with_in_edges(store, filter, twice);
        EXPECT_EQ(twice.out_off, once.out_off);
        EXPECT_EQ(twice.out_nbr, once.out_nbr);
        EXPECT_EQ(twice.in_off, once.in_off);
        EXPECT_EQ(twice.in_nbr, once.in_nbr);
    });
}

// A row lists its neighbours by edge id, not by when their edges arrived: every
// neighbour here is another node, so a row out of order reads differently.
TEST(GraphLiteSubgraphAlloc, LateEdgesAreListedByEdgeId) {
    struct Edge {
        graph_lite_id id;
        uint32_t from, to;
    };

    Store store;
    graph_lite_id id = 0;
    for (uint32_t node = 0; node < 6; ++node)
        ASSERT_EQ(store.node_add(node == 3 ? 2 : 1, &id), GRAPH_LITE_OK);
    ASSERT_EQ(store.edge_add(0, 2, 1, &id), GRAPH_LITE_OK); // edge 1
    ASSERT_EQ(store.edge_add(2, 0, 1, &id), GRAPH_LITE_OK); // edge 2
    store.adopt(store.build_compaction());
    store.reserve_ids(0, 20);
    for (const Edge& edge : std::vector<Edge>{{9, 0, 4},
                                              {3, 0, 1},
                                              {6, 0, 3},
                                              {5, 0, 5},
                                              {12, 4, 0},
                                              {8, 1, 0},
                                              {10, 3, 0},
                                              {7, 5, 0}}) {
        const std::vector<uint32_t> ends{0, std::max(edge.from, edge.to)};
        store.prepare_slots({}, {&edge.id, 1}, ends);
        store.slot_edge(edge.id, edge.from, edge.to, store.find_edge_tag(1));
    }
    ASSERT_FALSE(store.edges_in_id_order());

    const auto expect_rows = [&](const graph_lite_filter& tags, const std::vector<uint32_t>& out,
                                 const std::vector<uint32_t>& in) {
        const CompiledFilter filter(store, &tags);
        Subgraph graph = admitted_nodes(store, filter);
        with_out_edges(store, filter, graph);
        with_in_edges(store, filter, graph);
        const auto leaving = graph.out(0);
        const auto entering = graph.in(0);
        EXPECT_EQ(std::vector<uint32_t>(leaving.begin(), leaving.end()), out);
        EXPECT_EQ(std::vector<uint32_t>(entering.begin(), entering.end()), in);
    };
    expect_rows({{}, {}}, {2, 1, 5, 3, 4}, {2, 5, 1, 3, 4});
    expect_rows({{1}, {}}, {2, 1, 4, 3}, {2, 4, 1, 3}); // without node 3: 4 and 5 move down
}

// Posting lists say nothing about a filter without edge tags, and a graph can
// hold millions: blank them, and the copy is sized from the degrees all the same.
TEST(GraphLiteSubgraphAlloc, TagsAreNotReadWithoutAnEdgeFilter) {
    Store store = make_store(false, State::Compacted);
    Compaction blanked = store.build_compaction();
    auto base = std::make_shared<BaseSegment>(*blanked.base);
    const std::vector<uint64_t> zeros(base->edge_postings.offsets.size(), 0);
    base->edge_postings = {zeros, {}};
    blanked.base = std::move(base);
    store.adopt(std::move(blanked));

    const graph_lite_filter most{{1, 2, 3, 4, 5, 6, 7, 8, 9}, {}};
    const CompiledFilter filter(store, &most);
    Subgraph graph = admitted_nodes(store, filter);
    uint64_t leaving = 0;
    uint64_t entering = 0;
    for (const uint32_t node : graph.dense) {
        leaving += store.degree<true>(node);
        entering += store.degree<false>(node);
    }
    with_out_edges(store, filter, graph);
    EXPECT_GT(graph.out_nbr.size(), 0U);
    EXPECT_EQ(graph.out_nbr.capacity(), std::min(leaving, entering));
}

// A reader that has its answer stops the list there, in the base and in the
// overlay behind it: a limited walk must not read a busy node to the end.
TEST(GraphLiteSubgraphAlloc, AdjacencyStopsWhenTold) {
    for (const State state : {State::Compacted, State::Pending}) {
        const Store store = make_store(true, state);
        std::vector<uint32_t> all;
        store.for_each_adjacent<true>(0, [&](uint32_t, uint32_t edge) { all.push_back(edge); });
        for (const size_t stop : {size_t{1}, size_t{10}, all.size() - 1, all.size()}) {
            std::vector<uint32_t> seen;
            store.for_each_adjacent<true>(0, [&](uint32_t, uint32_t edge) {
                seen.push_back(edge);
                return seen.size() < stop;
            });
            EXPECT_EQ(seen, std::vector<uint32_t>(all.begin(),
                                                  all.begin() + static_cast<std::ptrdiff_t>(stop)))
                << stop;
        }
    }
}

} // namespace
