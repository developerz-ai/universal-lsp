// Batches through the C ABI: a batch-applied graph answers exactly like the
// same operations applied one call at a time (bulk build on an empty graph,
// overlay append on a large one), refusals leave the graph untouched and name
// the operation, and ids reserved out of order still read back ascending.
#include "graph-lite.h"

#include "graph_dump.hpp"
#include "model_test_support.h"
#include "persistence_temp_file.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <functional>
#include <iterator>
#include <random>
#include <string>
#include <vector>

namespace {

using graph_lite_test::dump;

const std::vector<std::string> kKeys{"a", "b", "c"};

struct BatchDeleter {
    void operator()(graph_lite_batch* b) const { graph_lite_batch_destroy(b); }
};

using BatchPtr = std::unique_ptr<graph_lite_batch, BatchDeleter>;

BatchPtr make_batch() {
    graph_lite_batch* raw = nullptr;
    EXPECT_EQ(graph_lite_batch_create(&raw), GRAPH_LITE_OK);
    return BatchPtr(raw);
}

// One random operation sequence, applied op by op to `direct` and recorded
// into `batch` with the ids `direct` issued. `fresh` graphs only: the batch's
// ids come from reservations on `target` that must line up with them.
class Scenario {
public:
    Scenario(uint64_t seed, graph_lite_graph* direct) : rng_(seed), direct_(direct) {
        for (const graph_lite_id id : graph_lite_test::drain(direct, GRAPH_LITE_CURSOR_NODES))
            nodes_.push_back(id);
        for (const graph_lite_id id : graph_lite_test::drain(direct, GRAPH_LITE_CURSOR_EDGES))
            edges_.push_back(id);
    }

    void run(graph_lite_batch* batch, int ops) {
        for (int i = 0; i < ops; ++i)
            step(batch);
    }

    std::vector<graph_lite_id> node_ids, edge_ids; // issued by `direct`, in order

private:
    template <typename T>
    T pick(std::vector<T>& v) {
        return v[rng_() % v.size()];
    }

    void step(graph_lite_batch* b) {
        const unsigned roll = static_cast<unsigned>(rng_() % 100);
        if (roll < 25 || nodes_.empty()) {
            const graph_lite_tag tag = rng_() % 4;
            const graph_lite_id id = add_node(direct_, tag);
            node_ids.push_back(id);
            nodes_.push_back(id);
            ASSERT_EQ(graph_lite_batch_add_node(b, id, tag), GRAPH_LITE_OK);
        } else if (roll < 65) {
            const graph_lite_id from = pick(nodes_);
            const graph_lite_id to = pick(nodes_);
            const graph_lite_tag tag = rng_() % 3;
            const graph_lite_id id = add_edge(direct_, from, to, tag);
            edge_ids.push_back(id);
            edges_.push_back(id);
            ASSERT_EQ(graph_lite_batch_add_edge(b, id, from, to, tag), GRAPH_LITE_OK);
        } else if (roll < 70) {
            const size_t at = rng_() % nodes_.size();
            const graph_lite_id id = nodes_[at];
            ASSERT_EQ(graph_lite_remove_node(direct_, id), GRAPH_LITE_OK);
            ASSERT_EQ(graph_lite_batch_remove_node(b, id), GRAPH_LITE_OK);
            nodes_.erase(nodes_.begin() + static_cast<std::ptrdiff_t>(at));
            prune_edges();
        } else if (roll < 75 && !edges_.empty()) {
            const size_t at = rng_() % edges_.size();
            ASSERT_EQ(graph_lite_remove_edge(direct_, edges_[at]), GRAPH_LITE_OK);
            ASSERT_EQ(graph_lite_batch_remove_edge(b, edges_[at]), GRAPH_LITE_OK);
            edges_.erase(edges_.begin() + static_cast<std::ptrdiff_t>(at));
        } else {
            set_property(b);
        }
    }

    void set_property(graph_lite_batch* b) {
        const bool on_edge = !edges_.empty() && rng_() % 2 == 0;
        const graph_lite_kind kind = on_edge ? GRAPH_LITE_EDGE : GRAPH_LITE_NODE;
        const graph_lite_id id = on_edge ? pick(edges_) : pick(nodes_);
        const char* key = kKeys[rng_() % kKeys.size()].c_str();
        const auto value = static_cast<int64_t>(rng_() % 1000);
        switch (rng_() % 4) {
        case 0:
            ASSERT_EQ(graph_lite_set_int(direct_, kind, id, key, value), GRAPH_LITE_OK);
            ASSERT_EQ(graph_lite_batch_set_int(b, kind, id, key, value), GRAPH_LITE_OK);
            break;
        case 1:
            ASSERT_EQ(
                graph_lite_set_double(direct_, kind, id, key, 0.5 * static_cast<double>(value)),
                GRAPH_LITE_OK);
            ASSERT_EQ(
                graph_lite_batch_set_double(b, kind, id, key, 0.5 * static_cast<double>(value)),
                GRAPH_LITE_OK);
            break;
        case 2:
            ASSERT_EQ(graph_lite_set_bool(direct_, kind, id, key, value % 2 == 0), GRAPH_LITE_OK);
            ASSERT_EQ(graph_lite_batch_set_bool(b, kind, id, key, value % 2 == 0), GRAPH_LITE_OK);
            break;
        default: {
            const std::string text = "v" + std::to_string(value);
            ASSERT_EQ(graph_lite_set_string(direct_, kind, id, key, text.c_str()), GRAPH_LITE_OK);
            ASSERT_EQ(graph_lite_batch_set_string(b, kind, id, key, text.c_str()), GRAPH_LITE_OK);
        }
        }
    }

    // An edge dies with its endpoint; forget the ones the graph cascaded.
    void prune_edges() {
        std::erase_if(edges_, [this](graph_lite_id e) {
            return graph_lite_edge_info(direct_, e, nullptr, nullptr, nullptr) != GRAPH_LITE_OK;
        });
    }

    std::mt19937_64 rng_;
    graph_lite_graph* direct_;
    std::vector<graph_lite_id> nodes_;
    std::vector<graph_lite_id> edges_;
};

// Reserve on `target` exactly the ids `direct` issued for the scenario.
void reserve_matching(graph_lite_graph* target, const Scenario& s) {
    graph_lite_id first = 0;
    if (!s.node_ids.empty()) {
        ASSERT_EQ(graph_lite_reserve_node_ids(target, s.node_ids.size(), &first), GRAPH_LITE_OK);
        ASSERT_EQ(first, s.node_ids.front());
    }
    if (!s.edge_ids.empty()) {
        ASSERT_EQ(graph_lite_reserve_edge_ids(target, s.edge_ids.size(), &first), GRAPH_LITE_OK);
        ASSERT_EQ(first, s.edge_ids.front());
    }
}

// Both graphs get the same prefix, op by op; returns the prefix's node ids.
void build_prefix(graph_lite_graph* a, graph_lite_graph* b, int nodes, int edges) {
    std::mt19937_64 rng(99);
    std::vector<graph_lite_id> ids;
    for (int i = 0; i < nodes; ++i) {
        const graph_lite_tag tag = rng() % 4;
        ids.push_back(add_node(a, tag));
        ASSERT_EQ(add_node(b, tag), ids.back());
    }
    for (int i = 0; i < edges; ++i) {
        const graph_lite_id from = ids[rng() % ids.size()];
        const graph_lite_id to = ids[rng() % ids.size()];
        ASSERT_EQ(add_edge(a, from, to), add_edge(b, from, to));
    }
}

TEST(GraphLiteBatch, BulkBuildOnEmptyGraphEqualsOpByOp) {
    for (const uint64_t seed : {1u, 2u, 3u}) {
        GraphPtr direct = make_graph();
        GraphPtr batched = make_graph();
        BatchPtr batch = make_batch();
        Scenario scenario(seed, direct.get());
        scenario.run(batch.get(), 3000);
        reserve_matching(batched.get(), scenario);
        ASSERT_EQ(graph_lite_batch_apply(batched.get(), batch.get(), nullptr), GRAPH_LITE_OK);
        EXPECT_EQ(dump(batched.get(), kKeys), dump(direct.get(), kKeys)) << "seed " << seed;
        double debt = 1;
        ASSERT_EQ(graph_lite_compaction_debt(batched.get(), &debt), GRAPH_LITE_OK);
        EXPECT_EQ(debt, 0.0) << "a bulk build lands in the base";
    }
}

TEST(GraphLiteBatch, SmallBatchOnLargeGraphEqualsOpByOp) {
    for (const uint64_t seed : {4u, 5u, 6u}) {
        GraphPtr direct = make_graph();
        GraphPtr batched = make_graph();
        build_prefix(direct.get(), batched.get(), 3000, 9000);
        BatchPtr batch = make_batch();
        Scenario scenario(seed, direct.get());
        scenario.run(batch.get(), 300);
        reserve_matching(batched.get(), scenario);
        ASSERT_EQ(graph_lite_batch_apply(batched.get(), batch.get(), nullptr), GRAPH_LITE_OK);
        EXPECT_EQ(dump(batched.get(), kKeys), dump(direct.get(), kKeys)) << "seed " << seed;
    }
}

// Two reservations applied in reverse order: the later ids land first, so
// the earlier ones are "late". Every listing still ascends, and the result
// equals one batch applying both in order — before and after compaction,
// and across a save and load.
TEST(GraphLiteBatch, OutOfOrderReservationsReadBackAscending) {
    GraphPtr g = make_graph();
    GraphPtr reference = make_graph();
    build_prefix(g.get(), reference.get(), 3000, 6000);
    const graph_lite_id hub = 1;
    graph_lite_id n1 = 0, n2 = 0, e1 = 0, e2 = 0;
    ASSERT_EQ(graph_lite_reserve_node_ids(g.get(), 4, &n1), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_reserve_edge_ids(g.get(), 4, &e1), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_reserve_node_ids(g.get(), 4, &n2), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_reserve_edge_ids(g.get(), 4, &e2), GRAPH_LITE_OK);
    const auto fill = [&](graph_lite_batch* b, graph_lite_id n, graph_lite_id e) {
        for (graph_lite_id k = 0; k < 4; ++k) {
            ASSERT_EQ(graph_lite_batch_add_node(b, n + k, 7), GRAPH_LITE_OK);
            ASSERT_EQ(graph_lite_batch_add_edge(b, e + k, hub, n + k, 3), GRAPH_LITE_OK);
            ASSERT_EQ(graph_lite_batch_set_int(b, GRAPH_LITE_NODE, n + k, "a",
                                               static_cast<int64_t>(n + k)),
                      GRAPH_LITE_OK);
        }
    };
    BatchPtr first = make_batch();
    BatchPtr second = make_batch();
    fill(first.get(), n1, e1);
    fill(second.get(), n2, e2);
    ASSERT_EQ(graph_lite_batch_apply(g.get(), second.get(), nullptr), GRAPH_LITE_OK);
    const graph_lite_id single = add_node(g.get(), 9); // issued above every reservation
    ASSERT_EQ(graph_lite_batch_apply(g.get(), first.get(), nullptr), GRAPH_LITE_OK);

    graph_lite_id r = 0;
    ASSERT_EQ(graph_lite_reserve_node_ids(reference.get(), 8, &r), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_reserve_edge_ids(reference.get(), 8, &r), GRAPH_LITE_OK);
    BatchPtr both = make_batch();
    fill(both.get(), n1, e1);
    fill(both.get(), n2, e2);
    ASSERT_EQ(graph_lite_batch_apply(reference.get(), both.get(), nullptr), GRAPH_LITE_OK);
    ASSERT_EQ(add_node(reference.get(), 9), single);

    const std::string want = dump(reference.get(), kKeys);
    EXPECT_EQ(dump(g.get(), kKeys), want);
    const Ids hub_out = out_of(g.get(), hub);
    EXPECT_TRUE(std::is_sorted(hub_out.begin(), hub_out.end()));

    const TempFile file("late-ids.bin");
    ASSERT_EQ(graph_lite_save(g.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    graph_lite_graph* loaded = nullptr;
    ASSERT_EQ(graph_lite_load(file.path.c_str(), &loaded, nullptr), GRAPH_LITE_OK);
    EXPECT_EQ(dump(loaded, kKeys), want);
    graph_lite_graph_destroy(loaded);

    ASSERT_EQ(graph_lite_compact(g.get()), GRAPH_LITE_OK);
    (void)add_node(g.get(), 1); // the next write installs the compaction
    (void)add_node(reference.get(), 1);
    EXPECT_EQ(dump(g.get(), kKeys), dump(reference.get(), kKeys));
}

// Every refusal names its operation and leaves the graph as it was.
TEST(GraphLiteBatch, RefusalsAreAtomicAndNameTheOperation) {
    GraphPtr g = make_graph();
    const graph_lite_id a = add_node(g.get());
    const graph_lite_id b = add_node(g.get());
    const graph_lite_id ab = add_edge(g.get(), a, b);
    graph_lite_id n = 0, e = 0;
    ASSERT_EQ(graph_lite_reserve_node_ids(g.get(), 2, &n), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_reserve_edge_ids(g.get(), 2, &e), GRAPH_LITE_OK);
    const std::string before = dump(g.get(), kKeys);

    struct Case {
        const char* what;
        std::function<void(graph_lite_batch*)> record;
        graph_lite_status status;
        uint64_t op;
    };

    const std::vector<Case> cases{
        {"unreserved node id",
         [&](graph_lite_batch* x) { (void)graph_lite_batch_add_node(x, n + 50, 1); },
         GRAPH_LITE_ERR_INVALID_ARGUMENT, 0},
        {"live id re-added", [&](graph_lite_batch* x) { (void)graph_lite_batch_add_node(x, a, 1); },
         GRAPH_LITE_ERR_INVALID_ARGUMENT, 0},
        {"duplicate in batch",
         [&](graph_lite_batch* x) {
             (void)graph_lite_batch_add_node(x, n, 1);
             (void)graph_lite_batch_add_node(x, n, 1);
         },
         GRAPH_LITE_ERR_INVALID_ARGUMENT, 1},
        {"missing endpoint",
         [&](graph_lite_batch* x) {
             (void)graph_lite_batch_add_node(x, n, 1);
             (void)graph_lite_batch_add_edge(x, e, n, n + 1, 1);
         },
         GRAPH_LITE_ERR_NOT_FOUND, 1},
        {"edge cascaded earlier",
         [&](graph_lite_batch* x) {
             (void)graph_lite_batch_set_int(x, GRAPH_LITE_NODE, a, "a", 1);
             (void)graph_lite_batch_remove_node(x, b);
             (void)graph_lite_batch_remove_edge(x, ab);
         },
         GRAPH_LITE_ERR_NOT_FOUND, 2},
        {"set after removal",
         [&](graph_lite_batch* x) {
             (void)graph_lite_batch_add_node(x, n, 1);
             (void)graph_lite_batch_remove_node(x, n);
             (void)graph_lite_batch_set_string(x, GRAPH_LITE_NODE, n, "b", "x");
         },
         GRAPH_LITE_ERR_NOT_FOUND, 2},
        {"edge into a removed fresh node",
         [&](graph_lite_batch* x) {
             (void)graph_lite_batch_add_node(x, n, 1);
             (void)graph_lite_batch_remove_node(x, n);
             (void)graph_lite_batch_add_edge(x, e, a, n, 1);
         },
         GRAPH_LITE_ERR_NOT_FOUND, 2},
    };
    for (const Case& c : cases) {
        BatchPtr batch = make_batch();
        c.record(batch.get());
        uint64_t op = 99;
        EXPECT_EQ(graph_lite_batch_apply(g.get(), batch.get(), &op), c.status) << c.what;
        EXPECT_EQ(op, c.op) << c.what;
        EXPECT_EQ(dump(g.get(), kKeys), before) << c.what;
    }
}

TEST(GraphLiteBatch, CascadesAndConsumesReservations) {
    GraphPtr g = make_graph();
    const graph_lite_id a = add_node(g.get());
    graph_lite_id n = 0, e = 0;
    ASSERT_EQ(graph_lite_reserve_node_ids(g.get(), 2, &n), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_reserve_edge_ids(g.get(), 2, &e), GRAPH_LITE_OK);
    BatchPtr batch = make_batch();
    ASSERT_EQ(graph_lite_batch_add_node(batch.get(), n, 5), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_add_edge(batch.get(), e, a, n, 1), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_add_edge(batch.get(), e + 1, n, n, 1), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_remove_node(batch.get(), a), GRAPH_LITE_OK); // kills e
    EXPECT_EQ(graph_lite_batch_size(batch.get()), 4u);
    ASSERT_EQ(graph_lite_batch_apply(g.get(), batch.get(), nullptr), GRAPH_LITE_OK);
    EXPECT_EQ(graph_lite_node_count(g.get()), 1u);
    EXPECT_EQ(graph_lite_edge_count(g.get()), 1u);
    EXPECT_EQ(out_of(g.get(), n), Ids{e + 1});
    // Applied ids are used: the same batch again is refused at its first add.
    uint64_t op = 99;
    EXPECT_EQ(graph_lite_batch_apply(g.get(), batch.get(), &op), GRAPH_LITE_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(op, 0u);
    // n + 1 stays reserved and unused; the single-op path never issues it.
    EXPECT_GT(add_node(g.get()), n + 1);
}

TEST(GraphLiteBatch, RecordingValidatesWithoutAGraph) {
    BatchPtr batch = make_batch();
    EXPECT_EQ(graph_lite_batch_add_node(batch.get(), 0, 1), GRAPH_LITE_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(graph_lite_batch_add_node(nullptr, 1, 1), GRAPH_LITE_ERR_INVALID_ARGUMENT);
    // Id 0 names nothing, as an endpoint too.
    EXPECT_EQ(graph_lite_batch_add_edge(batch.get(), 5, 0, 1, 1), GRAPH_LITE_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(graph_lite_batch_add_edge(batch.get(), 5, 1, 0, 1), GRAPH_LITE_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(graph_lite_batch_set_int(batch.get(), GRAPH_LITE_NODE, 1, nullptr, 1),
              GRAPH_LITE_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(graph_lite_batch_set_string(batch.get(), GRAPH_LITE_NODE, 1, "k", nullptr),
              GRAPH_LITE_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(graph_lite_batch_set_int(batch.get(), static_cast<graph_lite_kind>(7), 1, "k", 1),
              GRAPH_LITE_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(graph_lite_batch_size(batch.get()), 0u);
    EXPECT_EQ(graph_lite_batch_create(nullptr), GRAPH_LITE_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(graph_lite_batch_apply(nullptr, batch.get(), nullptr),
              GRAPH_LITE_ERR_INVALID_ARGUMENT);
    graph_lite_batch_destroy(nullptr);
}

TEST(GraphLiteBatch, ReservationsAreValidatedAndDisjoint) {
    GraphPtr g = make_graph();
    graph_lite_id first = 0;
    EXPECT_EQ(graph_lite_reserve_node_ids(g.get(), 0, &first), GRAPH_LITE_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(graph_lite_reserve_node_ids(g.get(), 1, nullptr), GRAPH_LITE_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(graph_lite_reserve_node_ids(g.get(), UINT64_MAX, &first),
              GRAPH_LITE_ERR_INVALID_ARGUMENT);
    ASSERT_EQ(graph_lite_reserve_node_ids(g.get(), 10, &first), GRAPH_LITE_OK);
    EXPECT_EQ(first, 1u);
    EXPECT_EQ(add_node(g.get()), 11u);
    ASSERT_EQ(graph_lite_reserve_node_ids(g.get(), 3, &first), GRAPH_LITE_OK);
    EXPECT_EQ(first, 12u);
}

// The id space ends at UINT64_MAX - 1: the counter may reach UINT64_MAX but an
// id there would wrap it to 0, and a saved file whose counter is below its own
// ids is unreadable. So the last add is refused, and what was added still
// saves and loads.
TEST(GraphLiteBatch, IdSpaceEndsWithoutWrapping) {
    GraphPtr g = make_graph();
    graph_lite_id first = 0;
    ASSERT_EQ(graph_lite_reserve_node_ids(g.get(), UINT64_MAX - 1, &first), GRAPH_LITE_OK);
    ASSERT_EQ(first, 1u);
    BatchPtr batch = make_batch();
    ASSERT_EQ(graph_lite_batch_add_node(batch.get(), UINT64_MAX - 1, 0), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_apply(g.get(), batch.get(), nullptr), GRAPH_LITE_OK);
    graph_lite_id id = 0;
    EXPECT_EQ(graph_lite_add_node(g.get(), 0, &id), GRAPH_LITE_ERR_OUT_OF_MEMORY);
    EXPECT_EQ(graph_lite_reserve_node_ids(g.get(), 1, &first), GRAPH_LITE_ERR_INVALID_ARGUMENT);
    EXPECT_EQ(graph_lite_node_count(g.get()), 1u);

    TempFile file("ids.glite");
    ASSERT_EQ(graph_lite_save(g.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    graph_lite_graph* raw = nullptr;
    ASSERT_EQ(graph_lite_load(file.path.c_str(), &raw, nullptr), GRAPH_LITE_OK);
    GraphPtr loaded(raw);
    EXPECT_EQ(dump(loaded.get()), dump(g.get()));
}

// One id near the top of the id space onto a dense base: the rank goes
// sparse for it, so nothing may size a direct table by that id (2^54 entries).
TEST(GraphLiteBatch, FarIdOnDenseBaseApplies) {
    GraphPtr g = make_graph();
    for (int i = 0; i < 1000; ++i)
        (void)add_node(g.get());
    ASSERT_EQ(graph_lite_compact(g.get()), GRAPH_LITE_OK);
    (void)add_node(g.get()); // installs: a dense base of ids 1..1000
    graph_lite_id first = 0;
    ASSERT_EQ(graph_lite_reserve_node_ids(g.get(), UINT64_MAX - 1 - 1001, &first), GRAPH_LITE_OK);
    BatchPtr batch = make_batch();
    ASSERT_EQ(graph_lite_batch_add_node(batch.get(), UINT64_MAX - 1, 0), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_apply(g.get(), batch.get(), nullptr), GRAPH_LITE_OK);
    graph_lite_tag tag = 9;
    EXPECT_EQ(graph_lite_node_tag(g.get(), UINT64_MAX - 1, &tag), GRAPH_LITE_OK);
    EXPECT_EQ(tag, 0U);
}

TEST(GraphLiteBatch, ConsecutiveFreshRunsKeepErrorOrderAndCanonicalBytes) {
    const auto setup = [] {
        auto g = make_graph();
        graph_lite_id first = 0;
        EXPECT_EQ(graph_lite_reserve_node_ids(g.get(), 3, &first), GRAPH_LITE_OK);
        EXPECT_EQ(graph_lite_reserve_edge_ids(g.get(), 2, &first), GRAPH_LITE_OK);
        return g;
    };
    auto graph = setup();
    const auto before = dump(graph.get());
    auto invalid = make_batch();
    ASSERT_EQ(graph_lite_batch_add_node(invalid.get(), 1, 2), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_add_edge(invalid.get(), 1, 1, 2, 3), GRAPH_LITE_OK);
    for (graph_lite_id id = 2; id <= 4; ++id)
        ASSERT_EQ(graph_lite_batch_add_node(invalid.get(), id, 2), GRAPH_LITE_OK);
    uint64_t error = 99;
    EXPECT_EQ(graph_lite_batch_apply(graph.get(), invalid.get(), &error), GRAPH_LITE_ERR_NOT_FOUND);
    EXPECT_EQ(error, 1U);
    EXPECT_EQ(dump(graph.get()), before);

    const auto record = [](graph_lite_batch* batch, bool reverse_nodes) {
        ASSERT_EQ(graph_lite_batch_add_node(batch, reverse_nodes ? 2 : 1, 2), GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_batch_add_node(batch, reverse_nodes ? 1 : 2, 2), GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_batch_add_edge(batch, 1, 1, 2, 3), GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_batch_add_node(batch, 3, 4), GRAPH_LITE_OK);
        ASSERT_EQ(graph_lite_batch_add_edge(batch, 2, 1, 3, 8), GRAPH_LITE_OK);
    };
    auto consecutive = make_batch();
    record(consecutive.get(), false);
    ASSERT_EQ(graph_lite_batch_apply(graph.get(), consecutive.get(), nullptr), GRAPH_LITE_OK);

    auto reordered = make_batch();
    record(reordered.get(), true);
    auto expected = setup();
    ASSERT_EQ(graph_lite_batch_apply(expected.get(), reordered.get(), nullptr), GRAPH_LITE_OK);
    EXPECT_EQ(dump(graph.get()), dump(expected.get()));

    const auto save_bytes = [](graph_lite_graph* g) {
        TempFile file("batch.glite");
        EXPECT_EQ(graph_lite_save(g, file.path.c_str(), nullptr), GRAPH_LITE_OK);
        std::ifstream in(file.path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    };
    const auto bytes = save_bytes(graph.get());
    ASSERT_FALSE(bytes.empty());
    EXPECT_EQ(bytes, save_bytes(expected.get()));
}

// The bulk base must use canonical first-use tag codes even for out-of-order adds.
TEST(GraphLiteBatch, BulkBuiltBaseSavesCanonically) {
    GraphPtr g = make_graph();
    graph_lite_id nodes = 0, edges = 0;
    ASSERT_EQ(graph_lite_reserve_node_ids(g.get(), 4, &nodes), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_reserve_edge_ids(g.get(), 3, &edges), GRAPH_LITE_OK);
    BatchPtr batch = make_batch();
    const graph_lite_tag tags[4] = {9, 4, 9, 7};
    for (const graph_lite_id k :
         {graph_lite_id{3}, graph_lite_id{1}, graph_lite_id{0}, graph_lite_id{2}})
        ASSERT_EQ(graph_lite_batch_add_node(batch.get(), nodes + k, tags[k]), GRAPH_LITE_OK);
    for (graph_lite_id k = 0; k < 3; ++k)
        ASSERT_EQ(graph_lite_batch_add_edge(batch.get(), edges + 2 - k, nodes + k, nodes + k + 1,
                                            k == 1 ? 8 : 2),
                  GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_apply(g.get(), batch.get(), nullptr), GRAPH_LITE_OK);
    TempFile file("bulk.glite");
    ASSERT_EQ(graph_lite_save(g.get(), file.path.c_str(), nullptr), GRAPH_LITE_OK);
    graph_lite_graph* raw = nullptr;
    ASSERT_EQ(graph_lite_load(file.path.c_str(), &raw, nullptr), GRAPH_LITE_OK);
    GraphPtr loaded(raw);
    EXPECT_EQ(dump(loaded.get()), dump(g.get()));
}

} // namespace
