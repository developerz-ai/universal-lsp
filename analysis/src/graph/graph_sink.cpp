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

GraphSink::Batch GraphSink::make_batch() {
    graph_lite_batch* batch = nullptr;
    check(graph_lite_batch_create(&batch), "make_batch", 0);
    return Batch(batch);
}

void GraphSink::apply(const Batch& batch) const {
    std::uint64_t refused = 0;
    const auto applied = graph_lite_batch_apply(graph_.get(), batch.get(), &refused);
    check(applied, "bring", refused);
}

void GraphSink::attach(std::shared_ptr<const SavedGraph> saved, FlatSet<GraphId> functions) {
    const auto end = saved->node_end();
    if (saved_ != nullptr || node_end_ != 1 || end == 0) {
        throw core::InvariantError("graph::GraphSink::attach",
                                   "a saved graph for one that has nodes, or up to node end 0",
                                   "attach once, to a fresh sink, up to a saved node end");
    }
    if (end > 1) {
        graph_lite_id first = 0;
        check(graph_lite_reserve_node_ids(graph_.get(), end - 1, &first), "attach", end);
        if (first != 1) {
            throw core::InvariantError("graph::GraphSink::attach",
                                       "a fresh graph reserved node ids from " +
                                           std::to_string(first) + ", not 1",
                                       "attach to a graph nothing was added to");
        }
    }
    saved_ = std::move(saved);
    functions_ = std::move(functions);
    here_.assign(end, Here::nothing);
    nodes_elsewhere_ = saved_->node_count();
    edges_elsewhere_ = saved_->edge_count();
    node_end_ = end;
}

void GraphSink::bring_alone(GraphId node, const Batch& batch) const {
    if (is_here(node, Here::node)) {
        return;
    }
    const auto kind = functions_.contains(node) ? NodeKind::function : saved_->kind(node);
    check(graph_lite_batch_add_node(batch.get(), node, tag(NodeTag{kind, Provenance::resolved})),
          "bring", node);
    here_[node] = Here::node;
    --nodes_elsewhere_;
}

void GraphSink::bring(std::span<const GraphId> nodes) const {
    const auto batch = make_batch();
    std::vector<EdgeEnds> edges;
    std::vector<EdgeEnds> touching;
    for (const auto node : nodes) {
        if (is_here(node, Here::edges)) {
            continue;
        }
        bring_alone(node, batch);
        here_[node] = Here::edges;
        touching.clear();
        saved_->add_edges(node, touching);
        for (const auto& e : touching) {
            const auto other = e.from == node ? e.to : e.from;
            if (other != node && is_here(other, Here::edges)) {
                continue; // it came with that one, and may be gone since
            }
            bring_alone(other, batch);
            edges.push_back(e);
        }
    }
    if (!edges.empty()) {
        graph_lite_id id = 0;
        check(graph_lite_reserve_edge_ids(graph_.get(), edges.size(), &id), "bring",
              edges.front().from);
        for (const auto& e : edges) {
            check(graph_lite_batch_add_edge(batch.get(), id++, e.from, e.to,
                                            tag(EdgeTag{e.kind, e.provenance, e.candidates})),
                  "bring", e.from);
        }
        edges_elsewhere_ -= edges.size();
    }
    if (graph_lite_batch_size(batch.get()) != 0) {
        apply(batch);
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
    check(graph_lite_add_node(graph_.get(), tag(NodeTag{kind, provenance}), &id), "add_node", 0);
    node_end_ = std::max(node_end_, id + 1);
    return id;
}

void GraphSink::remove_node(GraphId id) {
    bring(id); // or a node its edges lead to brings them back
    check(graph_lite_remove_node(graph_.get(), id), "remove_node", id);
}

GraphId GraphSink::add_edge(GraphId from, GraphId to, EdgeKind kind, Provenance provenance,
                            std::uint32_t candidates) {
    bring(from);
    if (!is_here(to, Here::node)) {
        const auto batch = make_batch();
        bring_alone(to, batch);
        apply(batch);
    }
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
    bring(node);
    auto out = list(graph_lite_out_edges, graph_.get(), node);
    const auto in = list(graph_lite_in_edges, graph_.get(), node);
    out.insert(out.end(), in.begin(), in.end());
    std::ranges::sort(out);
    const auto dup = std::ranges::unique(out);
    out.erase(dup.begin(), dup.end());
    return out;
}

std::vector<GraphId> GraphSink::out_edges(GraphId node) const {
    bring(node);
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
    bring(id);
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
    return nodes_elsewhere_ + graph_lite_node_count(graph_.get());
}

std::size_t GraphSink::edge_count() const noexcept {
    return edges_elsewhere_ + graph_lite_edge_count(graph_.get());
}

} // namespace ulsp::analysis::graph
