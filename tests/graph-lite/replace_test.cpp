// Replacing a live node by one of another tag. The C ABI has no tag setter: a
// node that must change its tag is removed (cutting its edges) and a new node
// is added and rewired. These tests do that on a graph whose nodes sit in a
// loaded or compacted base, not only in the write overlay, and check that the
// old node leaves no trace in any read, that tag filters see the new tag, and
// that saves, loads, compactions, snapshots and batches all agree. Public
// header only. Generic node/edge vocabulary only. Guard:
// scripts/lint/graph-lite-vocabulary.ts
#include "graph-lite.h"

#include "graph_dump.hpp"
#include "model_test_support.h"
#include "persistence_temp_file.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

using graph_lite_test::drain;
using graph_lite_test::dump;

const std::vector<std::string> kKeys{"name"};
constexpr graph_lite_tag kOldTag = 1;
constexpr graph_lite_tag kNewTag = 2;
constexpr graph_lite_tag kEdgeTag = 3;

struct BatchDeleter {
    void operator()(graph_lite_batch* b) const { graph_lite_batch_destroy(b); }
};

using BatchPtr = std::unique_ptr<graph_lite_batch, BatchDeleter>;

GraphPtr load(const std::string& path) {
    graph_lite_graph* raw = nullptr;
    EXPECT_EQ(graph_lite_load(path.c_str(), &raw, nullptr), GRAPH_LITE_OK) << path;
    return GraphPtr(raw);
}

void save(const graph_lite_graph* g, const std::string& path) {
    ASSERT_EQ(graph_lite_save(g, path.c_str(), nullptr), GRAPH_LITE_OK) << path;
}

// Saves to a fresh `name` in `dir` and loads it back. Never the same name twice:
// Windows refuses to overwrite an existing destination (persistence.md).
GraphPtr reloaded(const graph_lite_graph* g, const TempFile& dir, const std::string& name) {
    const std::string path = (dir.directory / name).string();
    save(g, path);
    return load(path);
}

// a -> x, x -> b, x -> x, c -> x, x -> c, b -> c; x is named.
struct Sample {
    graph_lite_id a, b, c, x;
};

Sample build_sample(graph_lite_graph* g) {
    Sample s{add_node(g, kOldTag), add_node(g, kOldTag), add_node(g, kOldTag),
             add_node(g, kOldTag)};
    (void)add_edge(g, s.a, s.x, kEdgeTag);
    (void)add_edge(g, s.x, s.b, kEdgeTag);
    (void)add_edge(g, s.x, s.x, kEdgeTag);
    (void)add_edge(g, s.c, s.x, kEdgeTag);
    (void)add_edge(g, s.x, s.c, kEdgeTag);
    (void)add_edge(g, s.b, s.c, kEdgeTag);
    EXPECT_EQ(graph_lite_set_string(g, GRAPH_LITE_NODE, s.x, "name", "old"), GRAPH_LITE_OK);
    return s;
}

// Replaces s.x by a node of kNewTag wired a -> y, y -> b, c -> y and named
// "new". Returns y.
graph_lite_id replace_directly(graph_lite_graph* g, const Sample& s) {
    EXPECT_EQ(graph_lite_remove_node(g, s.x), GRAPH_LITE_OK);
    const graph_lite_id y = add_node(g, kNewTag);
    (void)add_edge(g, s.a, y, kEdgeTag);
    (void)add_edge(g, y, s.b, kEdgeTag);
    (void)add_edge(g, s.c, y, kEdgeTag);
    EXPECT_EQ(graph_lite_set_string(g, GRAPH_LITE_NODE, y, "name", "new"), GRAPH_LITE_OK);
    return y;
}

Ids walk(const graph_lite_graph* g, graph_lite_id start, int filter, graph_lite_tag tag) {
    graph_lite_traversal* t = nullptr;
    EXPECT_EQ(graph_lite_traversal_open(g, start, GRAPH_LITE_WALK_BREADTH_FIRST,
                                        GRAPH_LITE_WALK_FORWARD, filter, tag, 0, 0, UINT64_MAX,
                                        UINT64_MAX, &t),
              GRAPH_LITE_OK);
    Ids seen;
    graph_lite_id id = kInvalidId;
    while (graph_lite_traversal_next(t, &id) == GRAPH_LITE_OK)
        seen.push_back(id);
    graph_lite_traversal_destroy(t);
    return seen;
}

class GraphLiteReplace : public ::testing::Test {
protected:
    void SetUp() override {
        const GraphPtr g = make_graph();
        sample = build_sample(g.get());
        save(g.get(), base.path);
    }

    TempFile base{"base.glite"};
    TempFile scratch{"scratch.glite"};
    Sample sample{};
};

TEST_F(GraphLiteReplace, OldNodeLeavesNoTraceOnALoadedGraph) {
    const GraphPtr g = load(base.path);
    const Ids old_edges = drain(g.get(), GRAPH_LITE_CURSOR_EDGES);
    const graph_lite_id y = replace_directly(g.get(), sample);

    for (const graph_lite_id loaded : {sample.a, sample.b, sample.c, sample.x})
        EXPECT_GT(y, loaded) << "a loaded id was issued again";
    graph_lite_tag tag = 0;
    EXPECT_EQ(graph_lite_node_tag(g.get(), sample.x, &tag), GRAPH_LITE_ERR_NOT_FOUND);
    graph_lite_value_kind kind{};
    EXPECT_EQ(graph_lite_property_kind(g.get(), GRAPH_LITE_NODE, sample.x, "name", &kind),
              GRAPH_LITE_ERR_NOT_FOUND);
    ASSERT_EQ(graph_lite_node_tag(g.get(), y, &tag), GRAPH_LITE_OK);
    EXPECT_EQ(tag, kNewTag);
    EXPECT_EQ(graph_lite_node_count(g.get()), 4u);
    EXPECT_EQ(graph_lite_edge_count(g.get()), 4u); // b -> c survives; three new

    // Only b -> c is left of the loaded edges, and nothing lists a cut one.
    const std::set<graph_lite_id> old(old_edges.begin(), old_edges.end());
    for (const graph_lite_id e : drain(g.get(), GRAPH_LITE_CURSOR_EDGES)) {
        graph_lite_id from = 0;
        graph_lite_id to = 0;
        ASSERT_EQ(graph_lite_edge_info(g.get(), e, &from, &to, &tag), GRAPH_LITE_OK);
        if (old.count(e) != 0) {
            EXPECT_TRUE(from == sample.b && to == sample.c) << "edge " << e << " outlived x";
        }
        EXPECT_NE(from, sample.x);
        EXPECT_NE(to, sample.x);
    }
    EXPECT_EQ(drain(g.get(), GRAPH_LITE_CURSOR_OUT_NEIGHBORS, sample.a), Ids{y});
    EXPECT_EQ(drain(g.get(), GRAPH_LITE_CURSOR_IN_NEIGHBORS, sample.b), Ids{y});
    EXPECT_EQ(drain(g.get(), GRAPH_LITE_CURSOR_OUT_NEIGHBORS, sample.c), Ids{y});
    EXPECT_EQ(drain(g.get(), GRAPH_LITE_CURSOR_IN_NEIGHBORS, sample.c), Ids{sample.b});

    // Tag filters see the new tag, never the old one.
    EXPECT_EQ(walk(g.get(), sample.a, 1, kOldTag), Ids{sample.a});
    EXPECT_EQ(walk(g.get(), sample.a, 1, kNewTag), (Ids{sample.a, y}));
    EXPECT_EQ(walk(g.get(), sample.a, 0, 0), (Ids{sample.a, y, sample.b, sample.c}));
}

TEST_F(GraphLiteReplace, SaveLoadAndCompactionKeepTheReplacement) {
    const GraphPtr g = load(base.path);
    const graph_lite_id y = replace_directly(g.get(), sample);
    const std::string expected = dump(g.get(), kKeys);

    const GraphPtr again = reloaded(g.get(), scratch, "again.glite");
    EXPECT_EQ(dump(again.get(), kKeys), expected);
    graph_lite_tag tag = 0;
    EXPECT_EQ(graph_lite_node_tag(again.get(), sample.x, &tag), GRAPH_LITE_ERR_NOT_FOUND);

    ASSERT_EQ(graph_lite_compact(g.get()), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_add_node(g.get(), kOldTag, &tag), GRAPH_LITE_OK); // installs it
    EXPECT_EQ(graph_lite_remove_node(g.get(), tag), GRAPH_LITE_OK);
    EXPECT_EQ(dump(g.get(), kKeys), expected);

    // A node added after the reload is never given x's or y's id.
    const graph_lite_id later = add_node(again.get(), kOldTag);
    EXPECT_GT(later, y);
}

TEST_F(GraphLiteReplace, BatchReplacementAnswersAsDirectCalls) {
    const GraphPtr direct = load(base.path);
    (void)replace_directly(direct.get(), sample);

    const GraphPtr batched = load(base.path);
    graph_lite_id y = kInvalidId;
    graph_lite_id e = kInvalidId;
    ASSERT_EQ(graph_lite_reserve_node_ids(batched.get(), 1, &y), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_reserve_edge_ids(batched.get(), 3, &e), GRAPH_LITE_OK);
    graph_lite_batch* raw = nullptr;
    ASSERT_EQ(graph_lite_batch_create(&raw), GRAPH_LITE_OK);
    const BatchPtr owned(raw);
    ASSERT_EQ(graph_lite_batch_remove_node(raw, sample.x), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_add_node(raw, y, kNewTag), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_add_edge(raw, e, sample.a, y, kEdgeTag), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_add_edge(raw, e + 1, y, sample.b, kEdgeTag), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_add_edge(raw, e + 2, sample.c, y, kEdgeTag), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_set_string(raw, GRAPH_LITE_NODE, y, "name", "new"), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_apply(batched.get(), raw, nullptr), GRAPH_LITE_OK);

    EXPECT_EQ(dump(batched.get(), kKeys), dump(direct.get(), kKeys));
}

TEST_F(GraphLiteReplace, RefusedBatchKeepsTheOldNode) {
    const GraphPtr g = load(base.path);
    const std::string before = dump(g.get(), kKeys);
    graph_lite_id y = kInvalidId;
    graph_lite_id e = kInvalidId;
    ASSERT_EQ(graph_lite_reserve_node_ids(g.get(), 1, &y), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_reserve_edge_ids(g.get(), 1, &e), GRAPH_LITE_OK);
    graph_lite_batch* raw = nullptr;
    ASSERT_EQ(graph_lite_batch_create(&raw), GRAPH_LITE_OK);
    const BatchPtr owned(raw);
    ASSERT_EQ(graph_lite_batch_remove_node(raw, sample.x), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_add_node(raw, y, kNewTag), GRAPH_LITE_OK);
    ASSERT_EQ(graph_lite_batch_add_edge(raw, e, sample.x, y, kEdgeTag), GRAPH_LITE_OK);

    uint64_t error_op = UINT64_MAX;
    EXPECT_EQ(graph_lite_batch_apply(g.get(), raw, &error_op), GRAPH_LITE_ERR_NOT_FOUND);
    EXPECT_EQ(error_op, 2u);
    EXPECT_EQ(dump(g.get(), kKeys), before);
    graph_lite_tag tag = 0;
    ASSERT_EQ(graph_lite_node_tag(g.get(), sample.x, &tag), GRAPH_LITE_OK);
    EXPECT_EQ(tag, kOldTag);
}

TEST_F(GraphLiteReplace, SnapshotTakenBeforeKeepsTheOldNode) {
    const GraphPtr g = load(base.path);
    const std::string before = dump(g.get(), kKeys);
    graph_lite_graph* raw = nullptr;
    ASSERT_EQ(graph_lite_snapshot(g.get(), &raw), GRAPH_LITE_OK);
    const GraphPtr snap(raw);

    (void)replace_directly(g.get(), sample);
    ASSERT_EQ(graph_lite_compact(g.get()), GRAPH_LITE_OK);
    (void)add_node(g.get(), kOldTag); // installs the compaction

    EXPECT_EQ(dump(snap.get(), kKeys), before);
    graph_lite_tag tag = 0;
    ASSERT_EQ(graph_lite_node_tag(snap.get(), sample.x, &tag), GRAPH_LITE_OK);
    EXPECT_EQ(tag, kOldTag);
    EXPECT_EQ(walk(snap.get(), sample.a, 1, kOldTag),
              (Ids{sample.a, sample.x, sample.b, sample.c}));
}

// What a naive store answers, rendered as graph_dump.hpp renders a graph.
struct Model {
    std::map<graph_lite_id, graph_lite_tag> nodes;

    struct Edge {
        graph_lite_id from, to;
    };

    std::map<graph_lite_id, Edge> edges;

    [[nodiscard]] std::string render() const {
        std::ostringstream out;
        out << "nodes " << nodes.size() << " edges " << edges.size() << '\n';
        for (const auto& [node, tag] : nodes) {
            Ids outs;
            Ids ins;
            for (const auto& [id, e] : edges) {
                if (e.from == node)
                    outs.push_back(id);
                if (e.to == node)
                    ins.push_back(id);
            }
            out << 'n' << node << " t" << tag << " deg " << outs.size() << '/' << ins.size()
                << " out";
            for (const graph_lite_id id : outs)
                out << ' ' << id;
            out << " in";
            for (const graph_lite_id id : ins)
                out << ' ' << id;
            out << '\n';
        }
        for (const auto& [id, e] : edges)
            out << 'e' << id << ' ' << e.from << "->" << e.to << " t" << kEdgeTag << '\n';
        return out.str();
    }
};

// Many replacements, each node's neighbours rewired to its replacement, with
// compactions and save/load round trips between them: after every step the
// graph answers what the model holds, and no id is ever issued twice.
TEST_F(GraphLiteReplace, RepeatedReplacementMatchesAModel) {
    GraphPtr g = load(base.path);
    Model model;
    for (const graph_lite_id n : drain(g.get(), GRAPH_LITE_CURSOR_NODES))
        model.nodes[n] = kOldTag;
    for (const graph_lite_id e : drain(g.get(), GRAPH_LITE_CURSOR_EDGES)) {
        graph_lite_id from = 0;
        graph_lite_id to = 0;
        graph_lite_tag tag = 0;
        ASSERT_EQ(graph_lite_edge_info(g.get(), e, &from, &to, &tag), GRAPH_LITE_OK);
        model.edges[e] = {from, to};
    }
    ASSERT_EQ(dump(g.get()), model.render());

    std::mt19937_64 random(20261219);
    std::set<graph_lite_id> issued;       // node ids, every one ever handed out
    std::set<graph_lite_id> issued_edges; // and edge ids: the model forgets removed ones
    for (const auto& [n, tag] : model.nodes)
        issued.insert(n);
    for (const auto& [e, edge] : model.edges)
        issued_edges.insert(e);
    for (int round = 0; round < 60; ++round) {
        auto victim = model.nodes.begin();
        std::advance(victim, static_cast<long>(random() % model.nodes.size()));
        const graph_lite_id old = victim->first;
        const graph_lite_tag tag = victim->second == kOldTag ? kNewTag : kOldTag;
        std::vector<Model::Edge> rewire;
        for (auto it = model.edges.begin(); it != model.edges.end();) {
            if (it->second.from == old || it->second.to == old) {
                rewire.push_back(it->second);
                it = model.edges.erase(it);
            } else {
                ++it;
            }
        }
        model.nodes.erase(victim);

        ASSERT_EQ(graph_lite_remove_node(g.get(), old), GRAPH_LITE_OK);
        const graph_lite_id fresh = add_node(g.get(), tag);
        ASSERT_TRUE(issued.insert(fresh).second) << "node id " << fresh << " issued twice";
        model.nodes[fresh] = tag;
        for (const Model::Edge& e : rewire) {
            const Model::Edge moved{e.from == old ? fresh : e.from, e.to == old ? fresh : e.to};
            const graph_lite_id edge = add_edge(g.get(), moved.from, moved.to, kEdgeTag);
            ASSERT_TRUE(issued_edges.insert(edge).second) << "edge id " << edge << " issued twice";
            model.edges[edge] = moved;
        }

        switch (random() % 4) {
        case 0: // the next round's first write installs it
            ASSERT_EQ(graph_lite_compact(g.get()), GRAPH_LITE_OK);
            break;
        case 1:
            g = reloaded(g.get(), scratch, "round" + std::to_string(round) + ".glite");
            break;
        default:
            break;
        }
        ASSERT_EQ(dump(g.get()), model.render()) << "round " << round;
    }
}

} // namespace
