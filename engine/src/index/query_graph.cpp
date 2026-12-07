#include "engine/index/query_graph.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <numeric>
#include <string>

namespace ulsp::indexer {
namespace {

using analysis::graph::EdgeKind;
using analysis::graph::Provenance;

void check(graph_lite_status status, const char* call, std::uint64_t id) {
    if (status != GRAPH_LITE_OK) {
        throw core::InvariantError("indexer::QueryGraph::build",
                                   std::string(call) + "(" + std::to_string(id) +
                                       ") failed: " + graph_lite_status_string(status),
                                   "the graph and the file records disagree; rebuild the index "
                                   "(`ulsp index --rebuild`)");
    }
}

std::int64_t edge_int(const graph_lite_graph* g, graph_lite_id e, const char* key,
                      std::int64_t absent) {
    std::int64_t value = 0;
    const auto status = graph_lite_get_int(g, GRAPH_LITE_EDGE, e, key, &value);
    if (status == GRAPH_LITE_ERR_NOT_FOUND) {
        return absent;
    }
    check(status, "graph_lite_get_int", e);
    return value;
}

} // namespace

QueryGraph QueryGraph::build(const graph_lite_graph* graph, std::vector<std::uint64_t> ids,
                             std::vector<NodeRef> refs) {
    if (ids.size() != refs.size()) {
        throw core::InvariantError("indexer::QueryGraph::build",
                                   std::to_string(ids.size()) + " ids for " +
                                       std::to_string(refs.size()) + " refs",
                                   "describe every node id once");
    }
    std::vector<std::uint32_t> order(ids.size());
    std::iota(order.begin(), order.end(), 0U);
    std::sort(order.begin(), order.end(), [&](auto a, auto b) { return ids[a] < ids[b]; });
    QueryGraph q;
    q.ids_.reserve(ids.size());
    q.refs_.reserve(ids.size());
    for (const auto i : order) {
        q.ids_.push_back(ids[i]);
        q.refs_.push_back(refs[i]);
    }
    if (std::adjacent_find(q.ids_.begin(), q.ids_.end()) != q.ids_.end()) {
        throw core::InvariantError("indexer::QueryGraph::build", "a node id is described twice",
                                   "the file records disagree with each other; rebuild the index");
    }

    std::vector<graph_lite_id> edges;
    std::vector<std::uint32_t> in_degree(q.ids_.size(), 0);
    q.out_offsets_.reserve(q.ids_.size() + 1);
    q.out_offsets_.push_back(0);
    std::vector<std::uint32_t> sources;
    for (std::uint32_t n = 0; n < q.ids_.size(); ++n) {
        std::size_t count = 0;
        auto status = graph_lite_out_edges(graph, q.ids_[n], nullptr, 0, &count);
        if (status == GRAPH_LITE_ERR_BUFFER_TOO_SMALL || status == GRAPH_LITE_OK) {
            edges.resize(count);
            if (count != 0) {
                check(graph_lite_out_edges(graph, q.ids_[n], edges.data(), edges.size(), &count),
                      "graph_lite_out_edges", q.ids_[n]);
            }
        } else {
            check(status, "graph_lite_out_edges", q.ids_[n]);
        }
        for (const graph_lite_id e : edges) {
            graph_lite_id to = 0;
            graph_lite_tag tag = 0;
            check(graph_lite_edge_info(graph, e, nullptr, &to, &tag), "graph_lite_edge_info", e);
            const auto kind = analysis::graph::edge_kind_from_tag(tag);
            const auto target = q.dense(to);
            if (!kind || !target) {
                throw core::InvariantError("indexer::QueryGraph::build",
                                           "edge " + std::to_string(e) +
                                               " has a foreign tag or ends at node " +
                                               std::to_string(to) + ", which no file record holds",
                                           "the graph and the file records disagree; rebuild the "
                                           "index (`ulsp index --rebuild`)");
            }
            q.out_.push_back(
                {*target, *kind,
                 static_cast<Provenance>(edge_int(graph, e, analysis::graph::kProvenanceKey, 0)),
                 static_cast<std::uint32_t>(
                     edge_int(graph, e, analysis::graph::kCandidatesKey, 0))});
            sources.push_back(n);
            ++in_degree[*target];
        }
        q.out_offsets_.push_back(static_cast<std::uint32_t>(q.out_.size()));
    }

    q.in_offsets_.assign(q.ids_.size() + 1, 0);
    for (std::uint32_t n = 0; n < q.ids_.size(); ++n) {
        q.in_offsets_[n + 1] = q.in_offsets_[n] + in_degree[n];
    }
    q.in_.resize(q.out_.size());
    std::vector<std::uint32_t> fill(q.in_offsets_.begin(), q.in_offsets_.end() - 1);
    for (std::size_t e = 0; e < q.out_.size(); ++e) {
        const QueryEdge& edge = q.out_[e];
        q.in_[fill[edge.node]++] = {sources[e], edge.kind, edge.provenance, edge.candidates};
    }
    return q;
}

std::optional<std::uint32_t> QueryGraph::dense(std::uint64_t id) const {
    const auto it = std::lower_bound(ids_.begin(), ids_.end(), id);
    if (it == ids_.end() || *it != id) {
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(it - ids_.begin());
}

std::span<const QueryEdge> QueryGraph::out(std::uint32_t node) const {
    return std::span<const QueryEdge>(out_).subspan(out_offsets_.at(node),
                                                    out_offsets_.at(node + 1) - out_offsets_[node]);
}

std::span<const QueryEdge> QueryGraph::in(std::uint32_t node) const {
    return std::span<const QueryEdge>(in_).subspan(in_offsets_.at(node),
                                                   in_offsets_.at(node + 1) - in_offsets_[node]);
}

} // namespace ulsp::indexer
