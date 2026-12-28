// The store's building blocks in isolation: the rank bitmap at its boundaries,
// and every builder under an allocation refusal at each of its allocation
// points (the countdown probe in alloc_probe.hpp). A refused build throws and
// leaves what it was built from untouched; a refused compaction leaves the
// graph answering exactly as before. Generic vocabulary only.
// Guard: scripts/lint/graph-lite-vocabulary.ts
#include "graph-lite.h"

#include "alloc_probe.hpp"
#include "model_test_support.h"
#include "store.hpp"
#include "visited.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <new>
#include <random>
#include <vector>

namespace {

using graph_lite::internal::BaseSegment;
using graph_lite::internal::build_base_segment;
using graph_lite::internal::IdColumn;
using graph_lite::internal::IdRank;
using graph_lite::internal::kNoIndex;
using graph_lite::internal::PropertyLayout;
using graph_lite::internal::PropertyStore;
using graph_lite::internal::SegmentRows;
using graph_lite::internal::TagTable;
using graph_lite_test::AllocProbe;

constexpr int kMaxThreshold = 256;

void expect_ranks(const IdRank& rank, const std::vector<uint64_t>& ids) {
    for (size_t i = 0; i < ids.size(); ++i)
        EXPECT_EQ(rank.lookup(ids[i]), i) << "id " << ids[i];
    for (const uint64_t id : ids) {
        if (id > 0 && !std::binary_search(ids.begin(), ids.end(), id - 1)) {
            EXPECT_EQ(rank.lookup(id - 1), kNoIndex) << "id " << id - 1;
        }
        if (id < UINT64_MAX && !std::binary_search(ids.begin(), ids.end(), id + 1)) {
            EXPECT_EQ(rank.lookup(id + 1), kNoIndex) << "id " << id + 1;
        }
    }
}

TEST(IdRankTest, BlockEdgesAndIdZero) {
    const std::vector<uint64_t> ids{1, 63, 64, 1023, 1024, 1025, 2047, 2048, 4095};
    const IdRank built = IdRank::build(ids);
    EXPECT_EQ(built.lookup(0), kNoIndex); // 0 never names an entity
    expect_ranks(built, ids);

    IdRank appended; // the same ids, one prepare/commit at a time
    for (const uint64_t id : ids) {
        appended.prepare(id);
        appended.commit(id);
    }
    EXPECT_EQ(appended.size(), ids.size());
    expect_ranks(appended, ids);
    EXPECT_EQ(IdRank{}.lookup(1), kNoIndex);
}

TEST(IdRankTest, SparseIdsCostBlocksNotRange) {
    const std::vector<uint64_t> ids{1, uint64_t{1} << 40, (uint64_t{1} << 40) + 1,
                                    uint64_t{1} << 62, UINT64_MAX};
    const IdRank built = IdRank::build(ids);
    EXPECT_FALSE(built.direct());
    EXPECT_LT(built.memory_bytes(), 4096u);
    expect_ranks(built, ids);

    IdRank appended;
    for (const uint64_t id : ids) {
        appended.prepare(id);
        appended.commit(id);
    }
    EXPECT_FALSE(appended.direct());
    expect_ranks(appended, ids);
}

TEST(IdRankTest, DenseIdsStayDirect) {
    std::vector<uint64_t> ids;
    for (uint64_t id = 1; id <= 50000; id += (id % 3 == 0 ? 2U : 1U))
        ids.push_back(id);
    const IdRank built = IdRank::build(ids);
    EXPECT_TRUE(built.direct());
    expect_ranks(built, ids);
}

// build() sets runs of consecutive ids a word at a time. Runs that start,
// end and span block and word edges, single ids between them, and gaps of
// whole blocks must rank exactly as ids appended one at a time do.
TEST(IdRankTest, BuildMatchesAppendsOverRunsAndGaps) {
    std::mt19937_64 rng(7);
    for (int round = 0; round < 16; ++round) {
        std::vector<uint64_t> ids;
        uint64_t id = 1 + rng() % 2048;
        while (ids.size() < 6000) {
            const uint64_t run = round % 4 == 0 ? 1 + rng() % 3 : 1 + rng() % 3000;
            for (uint64_t k = 0; k < run; ++k)
                ids.push_back(id++);
            id += rng() % 5 == 0 ? 1 + rng() % 5000 : 1 + rng() % 70;
        }
        IdRank appended;
        for (const uint64_t each : ids) {
            appended.prepare(each);
            appended.commit(each);
        }
        const IdRank built = IdRank::build(ids);
        ASSERT_EQ(built.size(), appended.size());
        EXPECT_EQ(built.direct(), appended.direct());
        for (uint64_t probe = 0; probe <= ids.back() + 1100; ++probe)
            ASSERT_EQ(built.lookup(probe), appended.lookup(probe))
                << "round " << round << ", id " << probe;
    }
}

TEST(IdRankTest, AbandonedPrepareIsInvisible) {
    IdRank rank;
    rank.prepare(5);
    rank.commit(5);
    rank.prepare(5000); // never committed: the call that wanted it failed later
    EXPECT_EQ(rank.lookup(5000), kNoIndex);
    rank.prepare(3000); // a later, smaller id still lands in order
    rank.commit(3000);
    expect_ranks(rank, {5, 3000});
}

// Run build() with the n-th allocation refused for every n until one goes
// through. A refusal must surface as bad_alloc and nothing else; on_refusal
// then checks what the refused build left behind. Every check runs outside the
// refusal scope: gtest allocates when it reports.
template <typename Build, typename OnRefusal>
void sweep(const char* what, Build&& build, OnRefusal&& on_refusal) {
    bool succeeded = false;
    for (int threshold = 1; threshold <= kMaxThreshold && !succeeded; ++threshold) {
        try {
            AllocProbe::Scope refusal(threshold);
            build();
            succeeded = true;
        } catch (const std::bad_alloc&) {
            on_refusal();
        }
    }
    EXPECT_TRUE(succeeded) << what << " never completed its allocations";
}

TEST(StoreCsrBuilders, RankBuildRefusalThrowsCleanly) {
    std::vector<uint64_t> ids;
    for (uint64_t id = 1; id < 5000; id += 3)
        ids.push_back(id);
    IdRank built;
    sweep("IdRank::build", [&] { built = IdRank::build(ids); }, [] {});
    expect_ranks(built, ids);
}

TEST(StoreCsrBuilders, SegmentBuildRefusalLeavesRowsIntact) {
    SegmentRows rows;
    rows.node_ids = {1, 2, 3};
    rows.node_tags = {0, 1, 0};
    rows.edge_ids = {1, 2, 3, 4};
    rows.edge_from = {0, 0, 1, 2};
    rows.edge_to = {1, 2, 2, 0};
    rows.edge_tags = {0, 0, 1, 1};
    const SegmentRows original = rows;
    BaseSegment segment;
    sweep(
        "build_base_segment", [&] { segment = build_base_segment(std::move(rows), 2, 2); },
        [&] {
            EXPECT_EQ(rows.edge_ids, original.edge_ids); // nothing moved out
            EXPECT_EQ(rows.edge_to, original.edge_to);
            EXPECT_EQ(rows.node_ids, original.node_ids);
        });
    EXPECT_EQ(std::vector<uint64_t>(segment.out_off.begin(), segment.out_off.end()),
              (std::vector<uint64_t>{0, 2, 3, 4}));
    EXPECT_EQ(std::vector<uint32_t>(segment.in_edge.begin(), segment.in_edge.end()),
              (std::vector<uint32_t>{3, 0, 1, 2}));
    EXPECT_EQ(std::vector<uint32_t>(segment.in_nbr.begin(), segment.in_nbr.end()),
              (std::vector<uint32_t>{2, 0, 0, 1}));
    EXPECT_EQ(segment.node_postings.of(0).size(), 2u);
    ASSERT_EQ(segment.edge_ids.size(), original.edge_ids.size());
    for (size_t e = 0; e < original.edge_ids.size(); ++e)
        EXPECT_EQ(segment.edge_ids[e], original.edge_ids[e]);
}

TEST(StoreCsrBuilders, OnlyIdsWithAGapAreListed) {
    const std::vector<std::vector<uint64_t>> following{
        {}, {1}, {7, 8, 9}, {UINT64_MAX - 2, UINT64_MAX - 1}};
    const std::vector<std::vector<uint64_t>> gaps{{1, 3}, {7, 8, 10}, {1, UINT64_MAX - 1}};
    for (const auto* lists : {&following, &gaps})
        for (const std::vector<uint64_t>& ids : *lists) {
            const IdColumn column(ids);
            EXPECT_EQ(column.listed().size(), lists == &gaps ? ids.size() : 0);
            EXPECT_EQ(column.empty(), ids.empty());
            ASSERT_EQ(column.size(), ids.size());
            for (size_t i = 0; i < ids.size(); ++i)
                EXPECT_EQ(column[i], ids[i]);
            if (!ids.empty()) {
                EXPECT_EQ(column.back(), ids.back());
            }
        }
}

TEST(StoreCsrBuilders, TagInternRefusalLeavesTableUnchanged) {
    TagTable table;
    for (uint64_t tag = 0; tag < 40; ++tag)
        (void)table.intern(tag * 1000);
    uint32_t code = kNoIndex;
    sweep(
        "TagTable::intern", [&] { code = table.intern(UINT64_MAX); },
        [&] {
            EXPECT_EQ(table.size(), 40u);
            EXPECT_EQ(table.find(UINT64_MAX), kNoIndex);
        });
    EXPECT_EQ(code, 40u);
    EXPECT_EQ(table.find(39000), 39u);
}

TEST(StoreCsrBuilders, PropertyRemapRefusalThrowsCleanly) {
    PropertyStore store;
    for (uint32_t owner = 0; owner < 30; ++owner)
        store.set(0, owner, 30, owner % 2 == 0 ? "even" : "odd", {GRAPH_LITE_VALUE_STRING, 0},
                  owner % 4 == 0 ? "x" : "y");
    std::vector<uint32_t> remap(30, kNoIndex);
    for (uint32_t owner = 0; owner < 30; ++owner) {
        if (owner % 3 == 0)
            remap[owner] = owner / 3;
        else
            store.erase_owner(0, owner); // a removed owner's cells go with it
    }
    PropertyLayout next;
    sweep(
        "PropertyStore::remapped", [&] { next = store.remapped(remap, 10, {}, 0); },
        [&] {
            graph_lite::internal::Cell cell;
            EXPECT_TRUE(store.find(0, 12, "even", &cell)); // the old layout still answers
        });
    store.adopt(std::move(next));
    graph_lite::internal::Cell cell;
    ASSERT_TRUE(store.find(0, 4, "even", &cell)); // old owner 12
    EXPECT_STREQ(store.text(cell.payload), "x");
    EXPECT_FALSE(store.find(0, 4, "odd", &cell));
    ASSERT_TRUE(store.find(0, 1, "odd", &cell)); // old owner 3
    EXPECT_STREQ(store.text(cell.payload), "y");
}

Ids snapshot_of(const graph_lite_graph* g) {
    graph_lite_cursor* cursor = nullptr;
    EXPECT_EQ(graph_lite_cursor_open(g, GRAPH_LITE_CURSOR_EDGES, 0, &cursor), GRAPH_LITE_OK);
    Ids ids;
    graph_lite_id id = 0;
    while (graph_lite_cursor_next(cursor, &id) == GRAPH_LITE_OK)
        ids.push_back(id);
    graph_lite_cursor_destroy(cursor);
    return ids;
}

// A compaction refused at any allocation leaves the overlay serving reads
// exactly as before; the one that completes changes no answer either.
TEST(StoreCsrBuilders, CompactionRefusalLeavesGraphUnchanged) {
    GraphPtr g = make_graph();
    Ids nodes;
    for (int i = 0; i < 12; ++i)
        nodes.push_back(add_node(g.get(), static_cast<graph_lite_tag>(i % 3)));
    for (int i = 0; i < 30; ++i) {
        const graph_lite_id e = add_edge(g.get(), nodes[static_cast<size_t>(i) % 12],
                                         nodes[static_cast<size_t>(i * 5) % 12], 4);
        ASSERT_EQ(graph_lite_set_int(g.get(), GRAPH_LITE_EDGE, e, "w", i), GRAPH_LITE_OK);
    }
    ASSERT_EQ(graph_lite_remove_node(g.get(), nodes[3]), GRAPH_LITE_OK);
    const Ids before = snapshot_of(g.get());
    const graph_lite_id probe_edge = before.back();
    sweep(
        "graph compaction", [&] { g->compact(); },
        [&] {
            EXPECT_EQ(snapshot_of(g.get()), before);
            EXPECT_GT(g->store.delta().edge_count(), 0u);
        });
    EXPECT_EQ(g->store.delta().edge_count(), 0u);
    EXPECT_EQ(snapshot_of(g.get()), before);
    int64_t w = -1;
    ASSERT_EQ(graph_lite_get_int(g.get(), GRAPH_LITE_EDGE, probe_edge, "w", &w), GRAPH_LITE_OK);
    EXPECT_EQ(w, 29);
}

// Adds that would trigger a compaction are refused whole: OOM, no id issued,
// nothing changed — and the retry compacts and lands.
TEST(StoreCsrBuilders, AddRefusedDuringTriggeredCompactionChangesNothing) {
    bool succeeded = false;
    for (int threshold = 1; threshold <= kMaxThreshold && !succeeded; ++threshold) {
        GraphPtr g = make_graph();
        Ids nodes;
        while (!g->store.wants_compaction())
            nodes.push_back(add_node(g.get()));
        graph_lite_id id = 0;
        graph_lite_status st = GRAPH_LITE_OK;
        {
            AllocProbe::Scope refusal(threshold);
            st = graph_lite_add_edge(g.get(), nodes.front(), nodes.back(), 1, &id);
        }
        if (st == GRAPH_LITE_OK) {
            succeeded = true;
            EXPECT_EQ(g->store.delta().node_count(), 0u); // compacted first
            EXPECT_EQ(graph_lite_edge_count(g.get()), 1u);
            continue;
        }
        EXPECT_EQ(st, GRAPH_LITE_ERR_OUT_OF_MEMORY) << "threshold " << threshold;
        EXPECT_EQ(id, 0u);
        EXPECT_EQ(graph_lite_edge_count(g.get()), 0u);
        EXPECT_EQ(graph_lite_node_count(g.get()), nodes.size());
        EXPECT_EQ(add_edge(g.get(), nodes.front(), nodes.back()), 1u); // first edge id
    }
    EXPECT_TRUE(succeeded);
}

// Set-only inserts carry no value; a later valued insert on the same page
// must not make them read as value 0. Paged from the start (65 > 4096/64).
TEST(VisitedTest, SetOnlyEntriesStayValuelessOnAValuedPage) {
    graph_lite::internal::Visited seen(4096, UINT64_MAX);
    for (uint32_t node = 0; node <= 64; ++node)
        ASSERT_TRUE(seen.insert(node));
    ASSERT_TRUE(seen.insert(65, 7));
    EXPECT_EQ(seen.find(0), graph_lite::internal::kNoIndex);
    EXPECT_EQ(seen.find(64), graph_lite::internal::kNoIndex);
    EXPECT_EQ(seen.find(65), 7U);
}

} // namespace
