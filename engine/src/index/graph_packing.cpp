// The edges of a graph as a checkpoint writes them. A graph adopted from the last checkpoint has
// most of them written already: what no commit touched is copied, not put together again.
#include "engine/core/error.hpp"
#include "engine/index/query_graph.hpp"

#include <string>
#include <utility>

namespace ulsp::indexer {
namespace {

core::InvariantError not_packable(const std::string& problem) {
    return {"indexer::QueryGraph::packed", problem,
            "rebuild the index (ulsp index --rebuild): its graph disagrees with itself"};
}

/// Those without candidates to `records`; the others.
std::vector<QueryEdge> split(const QueryEdges& edges, std::vector<QueryEdge>& records) {
    std::vector<QueryEdge> candidates;
    for (const QueryEdge& e : edges) {
        (e.candidates == 0 ? records : candidates).push_back(e);
    }
    return candidates;
}

} // namespace

EdgeRecords QueryGraph::stored_records(std::uint32_t node, EdgeSide side) const {
    const auto& ends = side == out_side ? base_out_ : base_in_;
    return std::size_t{node} + 1 < ends.size()
               ? blocks_[side]->records.subspan(ends[node], ends[node + 1] - ends[node])
               : EdgeRecords{};
}

QueryGraph::Packed QueryGraph::packed(std::span<const std::uint32_t> names) const {
    if (names.size() != ids_.size()) {
        throw not_packable(std::to_string(names.size()) + " names for " +
                           std::to_string(ids_.size()) + " nodes");
    }
    if (edges_ > kNoIndex) {
        throw not_packable("checkpoint edge count " + std::to_string(edges_) +
                           " does not fit the offset column");
    }
    const auto n = static_cast<std::uint32_t>(ids_.size());
    CandidateSetWriter sets(names, sets_);
    for (std::uint32_t v = 0; v < n; ++v) {
        if (out_[v].block != kNoIndex) {
            sets.leave(v, stored_records(v, out_side));
        }
    }
    std::vector<QueryEdge> changed; // the records of those nodes, one after the other
    std::vector<std::size_t> changed_ends;
    for (std::uint32_t v = 0; v < n; ++v) {
        if (out_[v].block != kNoIndex) {
            const auto named = sets.add(v, split(out(v), changed));
            changed.insert(changed.end(), named.begin(), named.end());
            changed_ends.push_back(changed.size());
        }
    }
    sets.number();

    Packed p;
    std::vector<QueryEdge> records;
    std::array<std::uint64_t, 2> certain{};
    const auto end_node = [&](EdgeSide side) {
        p.offsets[side].push_back(static_cast<std::uint32_t>(records.size()));
    };
    const auto keep = [&](EdgeSide side, QueryEdge record) {
        if (record.kind != EdgeRecords::names_set) {
            ++certain[side];
        } else if (const auto number = sets.number_of(record.node)) {
            record.node = *number;
        } else {
            return; // nobody is in the set any more
        }
        records.push_back(record);
    };
    end_node(out_side);
    std::size_t at = 0;
    auto end = changed_ends.begin();
    for (std::uint32_t v = 0; v < n; ++v) {
        if (out_[v].block != kNoIndex) {
            for (; at < *end; ++at) {
                keep(out_side, changed[at]);
            }
            ++end;
        } else {
            for (const QueryEdge record : stored_records(v, out_side)) {
                keep(out_side, record);
            }
        }
        end_node(out_side);
    }
    p.records[out_side] = EdgeRecords::pack(records);
    records.clear();

    // A node is a target of the sets that name it, whether its own edges changed or not.
    end_node(in_side);
    const auto memberships = sets.memberships();
    auto next = memberships.begin();
    std::vector<QueryEdge> own;
    for (std::uint32_t v = 0; v < n; ++v) {
        const bool stored = in_[v].block == kNoIndex;
        if (!stored) {
            own.clear();
            (void)split(in(v), own);
            for (const QueryEdge& record : own) {
                keep(in_side, record);
            }
        }
        for (const QueryEdge record : stored_records(v, in_side)) {
            if (stored || record.kind == EdgeRecords::names_set) {
                keep(in_side, record);
            }
        }
        for (; next != memberships.end() && next->node == v; ++next) {
            keep(in_side, {.node = next->set, .kind = EdgeRecords::names_set});
        }
        end_node(in_side);
    }
    if (certain[out_side] + sets.edges() != edges_ || certain[in_side] != certain[out_side]) {
        throw not_packable(std::to_string(certain[out_side]) + " edges out and " +
                           std::to_string(certain[in_side]) + " in, and " +
                           std::to_string(sets.edges()) + " in candidate sets, of " +
                           std::to_string(edges_));
    }
    p.records[in_side] = EdgeRecords::pack(records);
    p.sets = sets.finish();
    return p;
}

} // namespace ulsp::indexer
