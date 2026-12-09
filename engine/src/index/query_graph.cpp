#include "engine/index/query_graph.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace ulsp::indexer {
namespace {

core::InvariantError invalid_graph(const std::string& problem) {
    return {"indexer::QueryGraph", problem, "adopt the columns flatten() wrote together"};
}

core::CowArray<QueryGraph::Adj> checkpoint_adjacency(std::size_t nodes) {
    using Rows = core::CowArray<QueryGraph::Adj>;
    if (nodes == 0) {
        return {};
    }
    // Every row initially refers to its mapped offsets. Alias one immutable
    // page of that marker so only edited pages allocate writable rows.
    const auto shared = std::make_shared<const std::vector<QueryGraph::Adj>>(
        std::min(nodes, Rows::segment_size), QueryGraph::Adj{kNoIndex, 0, 0});
    const std::span<const QueryGraph::Adj> page(*shared);
    std::vector<std::span<const QueryGraph::Adj>> parts(1 + (nodes - 1) / Rows::segment_size, page);
    parts.back() = page.first(1 + (nodes - 1) % Rows::segment_size);
    return Rows::adopt_segments(parts, shared);
}

std::shared_ptr<const EdgeBlock> adopt_edges(const PackedQueryEdges& edges,
                                             const std::shared_ptr<const void>& keep) {
    auto block = std::make_shared<EdgeBlock>();
    block->keep = keep;
    block->packed = std::make_unique<const PackedQueryEdges>(edges);
    block->edges = QueryEdges(*block->packed);
    return block;
}

} // namespace

std::optional<std::uint32_t> QueryGraph::dense(std::uint64_t id) const {
    if (id == 0 || id >= dense_of_.size() || dense_of_[id] == kNoIndex) {
        return std::nullopt;
    }
    return dense_of_[id];
}

std::uint32_t QueryGraph::place(std::uint64_t id, NodeRef ref) {
    if (id == 0) {
        throw core::InvariantError("indexer::QueryGraph::place", "node id 0",
                                   "place nodes the materializer issued (ids start at 1)");
    }
    if (const auto known = dense(id)) {
        set_ref(*known, ref);
        return *known;
    }
    if (id >= dense_of_.size()) {
        dense_of_.resize(id + 1, kNoIndex);
    }
    const auto node = static_cast<std::uint32_t>(ids_.size());
    ids_.push_back(id);
    ref_files_.push_back(ref.file);
    ref_rows_.push_back(ref.row);
    out_.push_back({});
    in_.push_back({});
    dense_of_.set(id, node);
    ++live_;
    return node;
}

void QueryGraph::remove(std::uint32_t node) {
    const auto id = ids_.at(node);
    if (id == 0) {
        throw core::InvariantError("indexer::QueryGraph::remove",
                                   "node " + std::to_string(node) + " is already a tombstone",
                                   "remove each node once");
    }
    set_out(node, {});
    set_in(node, {});
    dense_of_.set(id, kNoIndex);
    ids_.set(node, 0);
    set_ref(node, {});
    --live_;
}

std::uint32_t QueryGraph::add_block(std::shared_ptr<const EdgeBlock> block) {
    blocks_.push_back(std::move(block));
    return static_cast<std::uint32_t>(blocks_.size() - 1);
}

void QueryGraph::account(const Adj& before, const Adj& after, bool out) {
    garbage_ += before.size;
    if (out) {
        edges_ = edges_ - before.size + after.size;
    }
}

void QueryGraph::set_out(std::uint32_t node, Adj adj) {
    account(out_adj(node), adj, true);
    out_.set(node, adj);
}

void QueryGraph::set_in(std::uint32_t node, Adj adj) {
    account(in_adj(node), adj, false);
    in_.set(node, adj);
}

QueryGraph QueryGraph::adopt(const Columns& c, const std::shared_ptr<const void>& keep) {
    const auto n = c.ids.size();
    if (n > kNoIndex || c.ref_files.size() != n || c.ref_rows.size() != n ||
        c.out.size() != n + 1 || c.in.size() != n + 1 || c.out[0] != 0 || c.in[0] != 0 ||
        c.out[n] != c.out_edges.size() || c.in[n] != c.in_edges.size() ||
        c.out_edges.size() != c.in_edges.size()) {
        throw invalid_graph("checkpoint adjacency size or endpoints do not match " +
                            std::to_string(n) + " nodes and " + std::to_string(c.out_edges.size()) +
                            " edges");
    }
    QueryGraph g;
    g.ids_ = c.ids;
    g.ref_files_ = c.ref_files;
    g.ref_rows_ = c.ref_rows;
    g.out_ = checkpoint_adjacency(n);
    g.in_ = g.out_;
    g.base_out_ = c.out;
    g.base_in_ = c.in;
    g.blocks_.push_back(adopt_edges(c.out_edges, keep));
    g.blocks_.push_back(adopt_edges(c.in_edges, keep));
    std::uint64_t max_id = 0;
    for (std::size_t v = 0; v < n; ++v) {
        max_id = std::max(max_id, c.ids[v]);
    }
    g.dense_of_.resize(max_id + 1, kNoIndex);
    // Edge targets are dense node positions. Keep one bit per live node so
    // neither direction needs to decode a packed ID for each edge.
    std::vector<bool> live(n);
    std::uint64_t out_start = 0;
    std::uint64_t in_start = 0;
    for (std::uint32_t v = 0; v < n; ++v) {
        const auto out_end = c.out[v + 1];
        const auto in_end = c.in[v + 1];
        if (out_start > out_end || in_start > in_end) {
            throw invalid_graph("node " + std::to_string(v) + " has descending edge offsets");
        }
        const auto id = c.ids[v];
        if (id == 0) {
            if (out_start != out_end || in_start != in_end) {
                throw invalid_graph("tombstoned node " + std::to_string(v) + " has edges");
            }
            continue;
        }
        out_start = out_end;
        in_start = in_end;
        if (g.dense_of_[id] != kNoIndex) {
            throw invalid_graph("node id " + std::to_string(id) + " twice");
        }
        g.dense_of_.set(id, v);
        live[v] = true;
        ++g.live_;
    }
    for (const auto* direction : std::array{&c.out_edges, &c.in_edges}) {
        for (std::size_t i = 0; i < direction->size(); ++i) {
            const auto edge = direction->endpoint(i);
            if (edge.node >= n || !live[edge.node] ||
                edge.kind > analysis::graph::EdgeKind::co_changes ||
                edge.provenance > analysis::graph::Provenance::synthesized) {
                throw invalid_graph("invalid edge naming node " + std::to_string(edge.node));
            }
        }
    }
    g.edges_ = c.out_edges.size();
    return g;
}

QueryGraph::Flat QueryGraph::flatten() const {
    Flat f;
    const auto n = ids_.size();
    if (edges_ > kNoIndex) {
        throw invalid_graph("checkpoint edge count " + std::to_string(edges_) +
                            " does not fit the offset column");
    }
    f.out.resize(n + 1);
    f.in.resize(n + 1);
    f.out_edges.reserve(edges_);
    f.in_edges.reserve(edges_);
    for (std::uint32_t v = 0; v < n; ++v) {
        const auto o = out(v);
        f.out_edges.insert(f.out_edges.end(), o.begin(), o.end());
        f.out[v + 1] = static_cast<std::uint32_t>(f.out_edges.size());
        const auto i = in(v);
        f.in_edges.insert(f.in_edges.end(), i.begin(), i.end());
        f.in[v + 1] = static_cast<std::uint32_t>(f.in_edges.size());
    }
    return f;
}

} // namespace ulsp::indexer
