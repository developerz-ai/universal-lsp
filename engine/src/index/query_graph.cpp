#include "engine/index/query_graph.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <tuple>
#include <unordered_set>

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

using analysis::graph::EdgeKind;

std::vector<QueryEdge> merged(const std::vector<QueryEdges>& lists) {
    std::vector<QueryEdge> out;
    for (const auto& list : lists) {
        for (const QueryEdge& e : list) {
            if (e.kind != EdgeKind::defines) {
                out.push_back(e);
            }
        }
    }
    if (lists.size() < 2) {
        return out;
    }
    const auto what = [](const QueryEdge& e) {
        return std::tuple{e.node, analysis::graph::certain_of(e.kind)};
    };
    std::ranges::sort(out, {}, [&](const QueryEdge& e) {
        return std::tuple{e.node, analysis::graph::certain_of(e.kind), e.kind, e.provenance,
                          e.candidates};
    });
    const auto again = std::ranges::unique(out, {}, what);
    out.erase(again.begin(), again.end());
    return out;
}

} // namespace

std::vector<std::uint32_t> QueryGraph::entity(std::uint32_t node) const {
    std::vector<std::uint32_t> out{node};
    std::unordered_set<std::uint32_t> seen;
    const auto add = [&](const QueryEdge& e) {
        if (e.kind == EdgeKind::defines && e.node != node && seen.insert(e.node).second) {
            out.push_back(e.node);
        }
    };
    for (const QueryEdge& e : in(node)) {
        add(e); // its definition
    }
    for (std::size_t i = 0, ends = out.size(); i < ends; ++i) {
        for (const QueryEdge& e : this->out(out[i])) {
            add(e);
        }
    }
    return out;
}

std::uint32_t QueryGraph::canonical(std::uint32_t node) const {
    const auto edges = in(node);
    const auto defined = std::ranges::find(edges, EdgeKind::defines, &QueryEdge::kind);
    return defined == edges.end() ? node : (*defined).node;
}

std::vector<std::uint32_t> QueryGraph::canonicals() const {
    std::vector<std::uint32_t> all(size());
    for (std::uint32_t n = 0; n < all.size(); ++n) {
        all[n] = canonical(n);
    }
    return all;
}

std::vector<QueryEdge> QueryGraph::entity_in(std::uint32_t node) const {
    std::vector<QueryEdges> lists;
    for (const auto n : entity(node)) {
        lists.push_back(in(n));
    }
    return merged(lists);
}

std::vector<QueryEdge> QueryGraph::entity_out(std::uint32_t node) const {
    std::vector<QueryEdges> lists;
    for (const auto n : entity(node)) {
        lists.push_back(out(n));
    }
    return merged(lists);
}

std::vector<QueryEdge> QueryGraph::steps(std::uint32_t node) const {
    const auto own = out(node);
    std::vector<QueryEdge> all(own.begin(), own.end());
    for (const QueryEdge& e : in(node)) {
        if (e.kind == EdgeKind::defines) {
            all.push_back(e);
        }
    }
    return all;
}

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
        refs_.set(*known, ref);
        return *known;
    }
    if (id >= dense_of_.size()) {
        dense_of_.resize(id + 1, kNoIndex);
    }
    const auto node = static_cast<std::uint32_t>(ids_.size());
    ids_.push_back(id);
    refs_.push_back(ref);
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
    refs_.set(node, {});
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
    if (n > kNoIndex || c.refs.size() != n || c.out.size() != n + 1 || c.in.size() != n + 1 ||
        c.out.front() != 0 || c.in.front() != 0 || c.out.back() != c.out_edges.size() ||
        c.in.back() != c.in_edges.size() || c.out_edges.size() != c.in_edges.size()) {
        throw invalid_graph("checkpoint adjacency size or endpoints do not match " +
                            std::to_string(n) + " nodes and " + std::to_string(c.out_edges.size()) +
                            " edges");
    }
    QueryGraph g;
    g.ids_ = c.ids;
    g.refs_ = c.refs;
    g.out_ = checkpoint_adjacency(n);
    g.in_ = g.out_;
    g.base_out_ = c.out;
    g.base_in_ = c.in;
    g.blocks_.push_back(std::make_shared<const EdgeBlock>(EdgeBlock{{}, c.out_edges, keep}));
    g.blocks_.push_back(std::make_shared<const EdgeBlock>(EdgeBlock{{}, c.in_edges, keep}));
    std::uint64_t max_id = 0;
    for (std::size_t v = 0; v < n; ++v) {
        max_id = std::max(max_id, c.ids[v]);
    }
    g.dense_of_.resize(max_id + 1, kNoIndex);
    for (std::uint32_t v = 0; v < n; ++v) {
        if (c.out[v] > c.out[v + 1] || c.in[v] > c.in[v + 1]) {
            throw invalid_graph("node " + std::to_string(v) + " has descending edge offsets");
        }
        if (c.ids[v] == 0) {
            if (c.out[v] != c.out[v + 1] || c.in[v] != c.in[v + 1]) {
                throw invalid_graph("tombstoned node " + std::to_string(v) + " has edges");
            }
            continue;
        }
        if (g.dense_of_[c.ids[v]] != kNoIndex) {
            throw invalid_graph("node id " + std::to_string(c.ids[v]) + " twice");
        }
        g.dense_of_.set(c.ids[v], v);
        ++g.live_;
    }
    for (const auto direction : std::array{c.out_edges, c.in_edges}) {
        for (const QueryEdge edge : direction) {
            if (edge.node >= n || c.ids[edge.node] == 0 ||
                edge.kind > analysis::graph::kLastEdgeKind ||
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
