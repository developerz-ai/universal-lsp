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
///
/// `joined` gains the nodes with a `defines` edge.
std::size_t checked_edges(const QueryGraph::Columns& c,
                          const std::array<std::span<const std::uint32_t>, 2>& offsets,
                          std::vector<bool>& joined) {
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
                    if (record.kind == EdgeKind::defines) {
                        joined[v] = true;
                    }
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
    if (!joined(node)) {
        return out;
    }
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
    if (!joined(node)) {
        return node;
    }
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

std::vector<QueryEdge> QueryGraph::entity_in(std::uint32_t node,
                                             std::vector<std::uint32_t>& sets) const {
    std::vector<QueryEdges> lists;
    for (const auto n : entity(node)) {
        const EdgeRecords all = records(in_adj(n));
        std::size_t own = all.size(); // the sets come last
        for (; own != 0 && all[own - 1].kind == EdgeRecords::names_set; --own) {
            sets.push_back(all[own - 1].node);
        }
        lists.emplace_back(all.subspan(0, own));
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

std::vector<QueryEdge> QueryGraph::entity_in(std::uint32_t node, EdgeKind kind) const {
    std::vector<QueryEdge> out;
    for (const auto n : entity(node)) {
        std::ranges::copy_if(records(in_adj(n)), std::back_inserter(out),
                             [&](const QueryEdge& e) { return e.kind == kind; });
    }
    return out;
}

std::vector<QueryEdge> QueryGraph::entity_out(std::uint32_t node, EdgeKind kind) const {
    std::vector<QueryEdge> out;
    for (const auto n : entity(node)) {
        std::ranges::copy_if(records(out_adj(n)), std::back_inserter(out),
                             [&](const QueryEdge& e) { return e.kind == kind; });
    }
    return out;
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
    if (id > std::numeric_limits<std::uint32_t>::max()) {
        throw core::InvariantError("indexer::QueryGraph::place",
                                   "node id " + std::to_string(id) + " does not fit in 32 bits",
                                   "rebuild the index (ulsp index --rebuild): its ids start anew");
    }
    if (const auto known = dense(id)) {
        set_ref(*known, ref);
        return *known;
    }
    if (id >= dense_of_.size()) {
        dense_of_.resize(id + 1, kNoIndex);
    }
    const auto node = static_cast<std::uint32_t>(ids_.size());
    ids_.push_back(static_cast<std::uint32_t>(id));
    stands_for_.push_back(kNoIndex);
    out_.push_back({});
    in_.push_back({});
    joined_.push_back(false);
    dense_of_.set(id, node);
    ++live_;
    set_ref(node, ref);
    return node;
}

void QueryGraph::set_ref(std::uint32_t node, NodeRef ref) {
    const bool file = ref.row == kNoIndex;
    const std::uint32_t at = file ? ref.file : ref.row;
    if (at >= (kNoIndex & ~file_bit)) {
        throw core::InvariantError("indexer::QueryGraph::set_ref",
                                   (file ? "file " : "row ") + std::to_string(at) +
                                       " does not fit in 31 bits",
                                   "point a live node at a file or a row of the read model");
    }
    // Compared first: to set what is there copies a page that a snapshot shares.
    if (const std::uint32_t what = file ? at | file_bit : at; stands_for_.at(node) != what) {
        stands_for_.set(node, what);
    }
    if (file) {
        return;
    }
    if (at >= row_file_.size()) {
        row_file_.resize(at + 1, kNoIndex);
    }
    if (row_file_[at] != ref.file) {
        row_file_.set(at, ref.file);
    }
}

void QueryGraph::remove(std::uint32_t node) {
    const auto id = ids_.at(node);
    if (id == 0) {
        throw core::InvariantError("indexer::QueryGraph::remove",
                                   "node " + std::to_string(node) + " is already a tombstone",
                                   "remove each node once");
    }
    set_out(node, {}, {});
    set_in(node, {}, {});
    dense_of_.set(id, kNoIndex);
    ids_.set(node, 0);
    stands_for_.set(node, kNoIndex);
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

void QueryGraph::join(std::uint32_t node, std::span<const QueryEdge> edges) {
    if (std::ranges::find(edges, EdgeKind::defines, &QueryEdge::kind) != edges.end()) {
        joined_.at(node) = true;
    }
}

void QueryGraph::set_out(std::uint32_t node, Adj adj, std::span<const QueryEdge> edges) {
    join(node, edges);
    account(out(node).size(), adj.size, true);
    out_.set(node, adj);
}

void QueryGraph::set_in(std::uint32_t node, Adj adj, std::span<const QueryEdge> edges) {
    join(node, edges);
    account(in(node).size(), adj.size, false);
    in_.set(node, adj);
}

std::vector<QueryEdge> QueryGraph::put_back(const EdgeRecords& all, EdgeSide side) const {
    std::size_t count = 0;
    for (const QueryEdge& record : all) {
        count += record.kind == EdgeRecords::names_set ? sets_.size(record.node, side) : 1;
    }
    std::vector<QueryEdge> edges;
    edges.reserve(count);
    for (const QueryEdge& record : all) {
        if (record.kind == EdgeRecords::names_set) {
            sets_.append(record.node, side, edges);
        } else {
            edges.push_back(record);
        }
    }
    // The order ReadModel keeps both directions in: by id, kind, provenance and count of
    // candidates. As one number, which a sort compares without looking an id up again.
    static_assert(analysis::graph::kLastEdgeKind < EdgeRecords::names_set);
    constexpr unsigned count_bits = 16;
    constexpr unsigned provenance_bits = 2;
    constexpr unsigned kind_bits = 5;
    static_assert(8 * sizeof(ids_[0]) + kind_bits + provenance_bits + count_bits <= 64);
    std::vector<std::pair<std::uint64_t, QueryEdge>> order;
    order.reserve(edges.size());
    for (const QueryEdge& e : edges) {
        std::uint64_t key = ids_[e.node]; // 32 bits, so none of it is shifted out
        key = key << kind_bits | static_cast<std::uint64_t>(e.kind);
        key = key << provenance_bits | static_cast<std::uint64_t>(e.provenance);
        order.emplace_back(key << count_bits | e.candidates, e);
    }
    std::ranges::sort(order, {}, &std::pair<std::uint64_t, QueryEdge>::first);
    std::ranges::transform(order, edges.begin(), &std::pair<std::uint64_t, QueryEdge>::second);
    return edges;
}

QueryGraph QueryGraph::adopt(const Columns& c, const std::shared_ptr<const void>& keep) {
    const auto n = c.ids.size();
    const std::array offsets{c.out, c.in};
    for (const EdgeSide side : {out_side, in_side}) {
        const auto& ends = offsets[side];
        if (n > kNoIndex || c.stands_for.size() != n || ends.size() != n + 1 || ends.front() != 0 ||
            ends.back() != c.records[side].size()) {
            throw invalid_graph("checkpoint adjacency size or endpoints do not match " +
                                std::to_string(n) + " nodes and " +
                                std::to_string(c.records[side].size()) + " records");
        }
    }
    QueryGraph g;
    g.ids_ = c.ids;
    g.stands_for_ = c.stands_for;
    g.row_file_ = c.row_file;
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
        max_id = std::max<std::uint64_t>(max_id, c.ids[v]);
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
        if (const auto what = c.stands_for[v];
            what == kNoIndex || ((what & file_bit) == 0 && what >= c.row_file.size())) {
            throw invalid_graph("node " + std::to_string(v) + " stands for no file and no row");
        }
        if (g.dense_of_[c.ids[v]] != kNoIndex) {
            throw invalid_graph("node id " + std::to_string(c.ids[v]) + " twice");
        }
        g.dense_of_.set(c.ids[v], v);
        ++g.live_;
    }
    g.joined_.resize(n, false);
    g.edges_ = checked_edges(c, offsets, g.joined_);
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
