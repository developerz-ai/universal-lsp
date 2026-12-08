#include "engine/index/query_graph.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <string>

namespace ulsp::indexer {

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
    account(out_.at(node), adj, true);
    out_.set(node, adj);
}

void QueryGraph::set_in(std::uint32_t node, Adj adj) {
    account(in_.at(node), adj, false);
    in_.set(node, adj);
}

QueryGraph QueryGraph::adopt(const Columns& c, const std::shared_ptr<const void>& keep) {
    const auto n = c.ids.size();
    if (c.refs.size() != n || c.out.size() != n || c.in.size() != n) {
        throw core::InvariantError(
            "indexer::QueryGraph::adopt",
            "columns of " + std::to_string(n) + ", " + std::to_string(c.refs.size()) + ", " +
                std::to_string(c.out.size()) + " and " + std::to_string(c.in.size()) + " nodes",
            "adopt the columns flatten() wrote together");
    }
    QueryGraph g;
    g.ids_ = core::CowArray<std::uint64_t>::adopt(c.ids, keep);
    g.refs_ = core::CowArray<NodeRef>::adopt(c.refs, keep);
    g.out_ = core::CowArray<Adj>::adopt(c.out, keep);
    g.in_ = core::CowArray<Adj>::adopt(c.in, keep);
    g.blocks_.push_back(std::make_shared<const EdgeBlock>(EdgeBlock{{}, c.out_edges, keep}));
    g.blocks_.push_back(std::make_shared<const EdgeBlock>(EdgeBlock{{}, c.in_edges, keep}));
    std::uint64_t max_id = 0;
    for (std::size_t v = 0; v < n; ++v) {
        max_id = std::max(max_id, c.ids[v]);
    }
    g.dense_of_.resize(max_id + 1, kNoIndex);
    for (std::uint32_t v = 0; v < n; ++v) {
        const auto check = [&](const Adj& a, std::uint32_t block, std::size_t edges) {
            if (a.size != 0 && (a.block != block || std::size_t{a.offset} + a.size > edges)) {
                throw core::InvariantError("indexer::QueryGraph::adopt",
                                           "node " + std::to_string(v) +
                                               " has edges outside its block",
                                           "adopt the columns flatten() wrote together");
            }
        };
        check(c.out[v], 0, c.out_edges.size());
        check(c.in[v], 1, c.in_edges.size());
        if (c.ids[v] == 0) {
            continue;
        }
        if (g.dense_of_[c.ids[v]] != kNoIndex) {
            throw core::InvariantError("indexer::QueryGraph::adopt",
                                       "node id " + std::to_string(c.ids[v]) + " twice",
                                       "adopt the columns flatten() wrote together");
        }
        g.dense_of_.set(c.ids[v], v);
        ++g.live_;
        g.edges_ += c.out[v].size;
    }
    for (const auto& e : c.out_edges) {
        if (e.node >= n || c.ids[e.node] == 0) {
            throw core::InvariantError("indexer::QueryGraph::adopt",
                                       "an edge ends at node " + std::to_string(e.node) +
                                           ", which is not live",
                                       "adopt the columns flatten() wrote together");
        }
    }
    return g;
}

QueryGraph::Flat QueryGraph::flatten() const {
    Flat f;
    const auto n = ids_.size();
    f.out.resize(n);
    f.in.resize(n);
    f.out_edges.reserve(edges_);
    f.in_edges.reserve(edges_);
    for (std::uint32_t v = 0; v < n; ++v) {
        const auto o = out(v);
        f.out[v] = {0, static_cast<std::uint32_t>(f.out_edges.size()),
                    static_cast<std::uint32_t>(o.size())};
        f.out_edges.insert(f.out_edges.end(), o.begin(), o.end());
        const auto i = in(v);
        f.in[v] = {1, static_cast<std::uint32_t>(f.in_edges.size()),
                   static_cast<std::uint32_t>(i.size())};
        f.in_edges.insert(f.in_edges.end(), i.begin(), i.end());
    }
    return f;
}

} // namespace ulsp::indexer
