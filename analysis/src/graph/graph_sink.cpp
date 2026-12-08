#include "analysis/graph/graph_sink.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <string>

namespace ulsp::analysis::graph {
namespace {

void check(graph_lite_status status, const char* op, GraphId id) {
    if (status != GRAPH_LITE_OK) {
        throw core::InvariantError(std::string("graph::GraphSink::") + op,
                                   std::string(graph_lite_status_string(status)) + " for id " +
                                       std::to_string(id),
                                   "the materializer's id bookkeeping drifted from the graph; "
                                   "an id it holds was never issued or was already removed");
    }
}

std::vector<GraphId> list(graph_lite_status (*fn)(const graph_lite_graph*, graph_lite_id,
                                                  graph_lite_id*, size_t, size_t*),
                          const graph_lite_graph* g, GraphId node) {
    std::size_t count = 0;
    if (const auto size = fn(g, node, nullptr, 0, &count);
        size != GRAPH_LITE_ERR_BUFFER_TOO_SMALL) {
        check(size, "incident_edges", node);
    }
    std::vector<GraphId> out(count);
    if (count != 0) {
        check(fn(g, node, out.data(), out.size(), &count), "incident_edges", node);
    }
    return out;
}

} // namespace

GraphSink::GraphSink() {
    graph_lite_graph* g = nullptr;
    check(graph_lite_graph_create(&g), "GraphSink", 0);
    graph_.reset(g);
}

GraphSink::~GraphSink() {
    graph_lite_batch_destroy(restoring_);
}

void GraphSink::begin_restore(GraphId node_end) {
    if (restoring_ != nullptr || node_count() != 0 || node_end == 0) {
        throw core::InvariantError("graph::GraphSink::begin_restore",
                                   "a restore into a non-empty graph, or to node end 0",
                                   "restore once, into a fresh sink, up to a saved node end");
    }
    if (node_end > 1) {
        graph_lite_id first = 0;
        check(graph_lite_reserve_node_ids(graph_.get(), node_end - 1, &first), "begin_restore",
              node_end);
        if (first != 1) {
            throw core::InvariantError("graph::GraphSink::begin_restore",
                                       "a fresh graph reserved node ids from " +
                                           std::to_string(first) + ", not 1",
                                       "restore into a graph nothing was added to");
        }
    }
    check(graph_lite_batch_create(&restoring_), "begin_restore", 0);
    node_end_ = node_end;
}

void GraphSink::restore_node(GraphId id, NodeKind kind) {
    if (restoring_ == nullptr || id == 0 || id >= node_end_) {
        throw core::InvariantError("graph::GraphSink::restore_node",
                                   "node " + std::to_string(id) + " outside [1, " +
                                       std::to_string(node_end_) + ") or no restore open",
                                   "begin_restore with the node end the cache saved");
    }
    check(graph_lite_batch_add_node(restoring_, id, tag(NodeTag{kind, Provenance::resolved})),
          "restore_node", id);
}

void GraphSink::restore_edges(std::span<const EdgeEnds> edges) {
    if (restoring_ == nullptr) {
        throw core::InvariantError("graph::GraphSink::restore_edges", "no restore open",
                                   "call begin_restore first");
    }
    if (edges.empty()) {
        return;
    }
    graph_lite_id id = 0;
    check(graph_lite_reserve_edge_ids(graph_.get(), edges.size(), &id), "restore_edges",
          edges.front().from);
    for (const auto& e : edges) {
        check(graph_lite_batch_add_edge(restoring_, id, e.from, e.to,
                                        tag(EdgeTag{e.kind, e.provenance, e.candidates})),
              "restore_edges", id);
        ++id;
    }
}

void GraphSink::finish_restore() {
    if (restoring_ == nullptr) {
        throw core::InvariantError("graph::GraphSink::finish_restore", "no restore open",
                                   "call begin_restore first");
    }
    std::uint64_t refused = 0;
    const auto applied = graph_lite_batch_apply(graph_.get(), restoring_, &refused);
    graph_lite_batch_destroy(restoring_);
    restoring_ = nullptr;
    check(applied, "finish_restore", refused);
}

void GraphSink::begin_file() {
    if (in_file_) {
        throw core::InvariantError("graph::GraphSink::begin_file", "a file write is already open",
                                   "commit_file() before starting the next file");
    }
    in_file_ = true;
}

void GraphSink::commit_file() {
    if (!in_file_) {
        throw core::InvariantError("graph::GraphSink::commit_file", "no file write is open",
                                   "call begin_file() first");
    }
    in_file_ = false;
}

GraphId GraphSink::add_node(NodeKind kind, Provenance provenance) {
    graph_lite_id id = 0;
    check(graph_lite_add_node(graph_.get(), tag(NodeTag{kind, provenance}), &id), "add_node", 0);
    node_end_ = std::max(node_end_, id + 1);
    return id;
}

void GraphSink::remove_node(GraphId id) {
    check(graph_lite_remove_node(graph_.get(), id), "remove_node", id);
}

GraphId GraphSink::add_edge(GraphId from, GraphId to, EdgeKind kind, Provenance provenance,
                            std::uint32_t candidates) {
    graph_lite_id id = 0;
    check(graph_lite_add_edge(graph_.get(), from, to, tag(EdgeTag{kind, provenance, candidates}),
                              &id),
          "add_edge", from);
    return id;
}

void GraphSink::remove_edge(GraphId id) {
    check(graph_lite_remove_edge(graph_.get(), id), "remove_edge", id);
}

std::vector<GraphId> GraphSink::incident_edges(GraphId node) const {
    auto out = list(graph_lite_out_edges, graph_.get(), node);
    const auto in = list(graph_lite_in_edges, graph_.get(), node);
    out.insert(out.end(), in.begin(), in.end());
    std::ranges::sort(out);
    const auto dup = std::ranges::unique(out);
    out.erase(dup.begin(), dup.end());
    return out;
}

std::vector<GraphId> GraphSink::out_edges(GraphId node) const {
    return list(graph_lite_out_edges, graph_.get(), node);
}

EdgeEnds GraphSink::edge(GraphId id) const {
    graph_lite_id from = 0;
    graph_lite_id to = 0;
    graph_lite_tag t = 0;
    check(graph_lite_edge_info(graph_.get(), id, &from, &to, &t), "edge", id);
    const auto decoded = edge_tag(t);
    if (!decoded) {
        throw core::InvariantError("graph::GraphSink::edge",
                                   "edge " + std::to_string(id) + " has foreign tag " +
                                       std::to_string(t),
                                   "only this sink writes the graph; something else did");
    }
    return {from, to, decoded->kind, decoded->provenance, decoded->candidates};
}

NodeTag GraphSink::node(GraphId id) const {
    graph_lite_tag t = 0;
    check(graph_lite_node_tag(graph_.get(), id, &t), "node", id);
    const auto decoded = node_tag(t);
    if (!decoded) {
        throw core::InvariantError("graph::GraphSink::node",
                                   "node " + std::to_string(id) + " has foreign tag " +
                                       std::to_string(t),
                                   "only this sink writes the graph; something else did");
    }
    return *decoded;
}

std::size_t GraphSink::node_count() const noexcept {
    return graph_lite_node_count(graph_.get());
}

std::size_t GraphSink::edge_count() const noexcept {
    return graph_lite_edge_count(graph_.get());
}

} // namespace ulsp::analysis::graph
