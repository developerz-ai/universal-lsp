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

GraphSink::GraphSink(graph_lite_graph* adopted) : graph_(adopted) {
    if (adopted == nullptr) {
        throw core::InvariantError("graph::GraphSink", "adopting a null graph",
                                   "pass the graph a cache loaded");
    }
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
    check(graph_lite_add_node(graph_.get(), tag(kind), &id), "add_node", 0);
    if (provenance != Provenance::resolved) { // the default is not stored
        check(graph_lite_set_int(graph_.get(), GRAPH_LITE_NODE, id, kProvenanceKey,
                                 static_cast<std::int64_t>(provenance)),
              "add_node", id);
    }
    return id;
}

void GraphSink::remove_node(GraphId id) {
    check(graph_lite_remove_node(graph_.get(), id), "remove_node", id);
}

GraphId GraphSink::add_edge(GraphId from, GraphId to, EdgeKind kind, Provenance provenance,
                            std::uint32_t candidates) {
    graph_lite_id id = 0;
    check(graph_lite_add_edge(graph_.get(), from, to, tag(kind), &id), "add_edge", from);
    if (provenance != Provenance::resolved) { // the default is not stored
        check(graph_lite_set_int(graph_.get(), GRAPH_LITE_EDGE, id, kProvenanceKey,
                                 static_cast<std::int64_t>(provenance)),
              "add_edge", id);
    }
    if (candidates != 0) {
        check(graph_lite_set_int(graph_.get(), GRAPH_LITE_EDGE, id, kCandidatesKey, candidates),
              "add_edge", id);
    }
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
    const auto kind = edge_kind_from_tag(t);
    if (!kind) {
        throw core::InvariantError("graph::GraphSink::edge",
                                   "edge " + std::to_string(id) + " has foreign tag " +
                                       std::to_string(t),
                                   "only this sink writes the graph; something else did");
    }
    return {from, to, *kind};
}

NodeKind GraphSink::node_kind(GraphId id) const {
    graph_lite_tag t = 0;
    check(graph_lite_node_tag(graph_.get(), id, &t), "node_kind", id);
    const auto kind = node_kind_from_tag(t);
    if (!kind) {
        throw core::InvariantError("graph::GraphSink::node_kind",
                                   "node " + std::to_string(id) + " has foreign tag " +
                                       std::to_string(t),
                                   "only this sink writes the graph; something else did");
    }
    return *kind;
}

Provenance GraphSink::node_provenance(GraphId id) const {
    return provenance(GRAPH_LITE_NODE, id, "node_provenance");
}

Provenance GraphSink::edge_provenance(GraphId id) const {
    return provenance(GRAPH_LITE_EDGE, id, "edge_provenance");
}

Provenance GraphSink::provenance(graph_lite_kind kind, GraphId id, const char* op) const {
    std::int64_t value = 0;
    const auto status = graph_lite_get_int(graph_.get(), kind, id, kProvenanceKey, &value);
    if (status == GRAPH_LITE_ERR_NOT_FOUND) {
        // Absent is the default (`resolved`) — unless the entity itself is gone.
        graph_lite_tag t = 0;
        check(kind == GRAPH_LITE_NODE
                  ? graph_lite_node_tag(graph_.get(), id, &t)
                  : graph_lite_edge_info(graph_.get(), id, nullptr, nullptr, &t),
              op, id);
        return Provenance::resolved;
    }
    check(status, op, id);
    return static_cast<Provenance>(value);
}

std::uint32_t GraphSink::edge_candidates(GraphId id) const {
    std::int64_t value = 0;
    const auto status =
        graph_lite_get_int(graph_.get(), GRAPH_LITE_EDGE, id, kCandidatesKey, &value);
    if (status == GRAPH_LITE_ERR_NOT_FOUND) {
        return 0;
    }
    check(status, "edge_candidates", id);
    return static_cast<std::uint32_t>(value);
}

std::size_t GraphSink::node_count() const noexcept {
    return graph_lite_node_count(graph_.get());
}

std::size_t GraphSink::edge_count() const noexcept {
    return graph_lite_edge_count(graph_.get());
}

} // namespace ulsp::analysis::graph
