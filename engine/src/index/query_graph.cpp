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
    return {"indexer::QueryGraph", problem, "adopt the columns packed() wrote together"};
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

/// Checks every record and set of a checkpoint; the number of edges they stand for.
///
/// What a node's records can make a reader allocate stays within the size of the file:
/// they name each set once at most, so no more edges than the sets have members.
std::size_t checked_edges(const QueryGraph::Columns& c,
                          const std::array<std::span<const std::uint32_t>, 2>& offsets) {
    const auto n = c.ids.size();
    const auto check = [&](const QueryEdge& edge) {
        if (edge.node >= n || c.ids[edge.node] == 0 || edge.kind > analysis::graph::kLastEdgeKind ||
            edge.provenance > analysis::graph::Provenance::synthesized) {
            throw invalid_graph("invalid edge naming node " + std::to_string(edge.node));
        }
    };
    c.sets.check_rows();
    std::array<std::uint64_t, 2> edges{};
    for (const EdgeSide side : {out_side, in_side}) {
        for (const QueryEdge member : c.sets.members[side]) {
            check(member);
        }
        std::vector<std::uint32_t> named(c.sets.size());
        for (std::size_t v = 0; v < n; ++v) {
            std::uint32_t after = 0; // the least set the next record may name
            for (const QueryEdge record : c.records[side].subspan(
                     offsets[side][v], offsets[side][v + 1] - offsets[side][v])) {
                if (record.kind != EdgeRecords::names_set) {
                    if (after != 0) {
                        throw invalid_graph("node " + std::to_string(v) +
                                            " has an edge after its candidate sets");
                    }
                    check(record);
                    ++edges[side];
                    continue;
                }
                if (record.node < after || record.node >= c.sets.size()) {
                    throw invalid_graph("node " + std::to_string(v) + " names candidate set " +
                                        std::to_string(record.node) + " of " +
                                        std::to_string(c.sets.size()) + ", or twice");
                }
                after = record.node + 1;
                ++named[record.node];
            }
        }
        // A set's targets are the nodes that name it from the other end.
        for (std::uint32_t s = 0; s < named.size(); ++s) {
            const auto own = c.sets.size(s, side == out_side ? in_side : out_side);
            if (named[s] != own) {
                throw invalid_graph("candidate set " + std::to_string(s) + " has " +
                                    std::to_string(own) + " members and " +
                                    std::to_string(named[s]) + " nodes that name it");
            }
            edges[side] += std::uint64_t{named[s]} * c.sets.size(s, side);
        }
    }
    if (edges[out_side] != edges[in_side] || edges[out_side] > kNoIndex) {
        throw invalid_graph(std::to_string(edges[out_side]) + " edges out and " +
                            std::to_string(edges[in_side]) + " in");
    }
    return edges[out_side];
}

} // namespace

std::vector<std::uint32_t> QueryGraph::entity(std::uint32_t node) const {
    std::vector<std::uint32_t> out{node};
    std::unordered_set<std::uint32_t> seen;
    // A `defines` edge has no candidates, so it is a record of its own.
    const auto add = [&](const QueryEdge& e) {
        if (e.kind == EdgeKind::defines && e.node != node && seen.insert(e.node).second) {
            out.push_back(e.node);
        }
    };
    for (const QueryEdge& e : records(in_adj(node))) {
        add(e); // its definition
    }
    for (std::size_t i = 0, ends = out.size(); i < ends; ++i) {
        for (const QueryEdge& e : records(out_adj(out[i]))) {
            add(e);
        }
    }
    return out;
}

std::uint32_t QueryGraph::canonical(std::uint32_t node) const {
    const auto edges = records(in_adj(node));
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

void QueryGraph::account(std::size_t before, std::size_t after, bool out) {
    garbage_ += before;
    if (out) {
        edges_ = edges_ - before + after;
    }
}

void QueryGraph::set_out(std::uint32_t node, Adj adj) {
    account(out(node).size(), adj.size, true);
    out_.set(node, adj);
}

void QueryGraph::set_in(std::uint32_t node, Adj adj) {
    account(in(node).size(), adj.size, false);
    in_.set(node, adj);
}

std::vector<QueryEdge> QueryGraph::put_back(const EdgeRecords& all, EdgeSide side) const {
    std::vector<QueryEdge> edges;
    for (const QueryEdge& record : all) {
        if (record.kind == EdgeRecords::names_set) {
            sets_.append(record.node, side, edges);
        } else {
            edges.push_back(record);
        }
    }
    // The order ReadModel keeps both directions in.
    std::ranges::sort(edges, {}, [&](const QueryEdge& e) {
        return std::tuple{ids_[e.node], e.kind, e.provenance, e.candidates};
    });
    return edges;
}

QueryGraph QueryGraph::adopt(const Columns& c, const std::shared_ptr<const void>& keep) {
    const auto n = c.ids.size();
    const std::array offsets{c.out, c.in};
    for (const EdgeSide side : {out_side, in_side}) {
        const auto& ends = offsets[side];
        if (n > kNoIndex || c.refs.size() != n || ends.size() != n + 1 || ends.front() != 0 ||
            ends.back() != c.records[side].size()) {
            throw invalid_graph("checkpoint adjacency size or endpoints do not match " +
                                std::to_string(n) + " nodes and " +
                                std::to_string(c.records[side].size()) + " records");
        }
    }
    QueryGraph g;
    g.ids_ = c.ids;
    g.refs_ = c.refs;
    g.out_ = checkpoint_adjacency(n);
    g.in_ = g.out_;
    g.base_out_ = c.out;
    g.base_in_ = c.in;
    g.sets_ = c.sets;
    for (const EdgeRecords& records : c.records) {
        g.blocks_.push_back(std::make_shared<const EdgeBlock>(EdgeBlock{{}, records, keep}));
    }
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
    g.edges_ = checked_edges(c, offsets);
    return g;
}

QueryGraph::Packed QueryGraph::packed(std::span<const std::uint32_t> names) const {
    if (names.size() != ids_.size()) {
        throw invalid_graph(std::to_string(names.size()) + " names for " +
                            std::to_string(ids_.size()) + " nodes");
    }
    if (edges_ > kNoIndex) {
        throw invalid_graph("checkpoint edge count " + std::to_string(edges_) +
                            " does not fit the offset column");
    }
    Packed p;
    const auto n = static_cast<std::uint32_t>(ids_.size());
    CandidateSetWriter sets(names);
    std::vector<QueryEdge> records;
    // The edges without candidates to `records`, the others back.
    const auto split = [&](const QueryEdges& edges) {
        std::vector<QueryEdge> candidates;
        for (const QueryEdge& e : edges) {
            (e.candidates == 0 ? records : candidates).push_back(e);
        }
        return candidates;
    };
    const auto end_node = [&](EdgeSide side) {
        p.offsets[side].push_back(static_cast<std::uint32_t>(records.size()));
    };
    end_node(out_side);
    for (std::uint32_t v = 0; v < n; ++v) {
        const auto named = sets.add(v, split(out(v)));
        records.insert(records.end(), named.begin(), named.end());
        end_node(out_side);
    }
    p.records[out_side] = EdgeRecords::pack(records);
    records.clear();
    end_node(in_side);
    const auto memberships = sets.memberships();
    auto next = memberships.begin();
    std::uint64_t candidates = 0;
    for (std::uint32_t v = 0; v < n; ++v) {
        candidates += split(in(v)).size();
        for (; next != memberships.end() && next->node == v; ++next) {
            records.push_back({.node = next->set, .kind = EdgeRecords::names_set});
        }
        end_node(in_side);
    }
    if (candidates != sets.edges()) {
        throw invalid_graph(std::to_string(sets.edges()) + " candidate edges out and " +
                            std::to_string(candidates) + " in");
    }
    p.records[in_side] = EdgeRecords::pack(records);
    p.sets = sets.finish();
    return p;
}

} // namespace ulsp::indexer
