#include "engine/index/candidate_sets.hpp"

#include "engine/core/error.hpp"
#include "engine/core/hash.hpp"

#include <algorithm>
#include <string_view>
#include <tuple>
#include <type_traits>

namespace ulsp::indexer {
namespace {

core::InvariantError invalid_sets(const std::string& problem) {
    return {"indexer::CandidateSets", problem,
            "adopt the rows and members finish() wrote together"};
}

} // namespace

void CandidateSets::append(std::uint32_t set, EdgeSide side, std::vector<QueryEdge>& edges) const {
    const auto candidates = static_cast<std::uint16_t>(rows[set].candidates);
    for (QueryEdge edge : members[side].subspan(rows[set].first[side], size(set, side))) {
        edge.candidates = candidates;
        edges.push_back(edge);
    }
}

void CandidateSets::check_rows() const {
    if (rows.empty()) {
        throw invalid_sets("the row that ends the last candidate set is missing");
    }
    for (const EdgeSide side : {out_side, in_side}) {
        if (rows.front().first[side] != 0 || rows.back().first[side] != members[side].size()) {
            throw invalid_sets("candidate sets do not cover their members");
        }
    }
    for (std::size_t s = 0; s < size(); ++s) {
        const Row& row = rows[s];
        const Row& next = rows[s + 1];
        // A set nobody is in, or with nothing in it, has no edge and no reason to be there.
        if (row.first[out_side] >= next.first[out_side] ||
            row.first[in_side] >= next.first[in_side]) {
            throw invalid_sets("candidate set " + std::to_string(s) +
                               " is empty or begins after the next one");
        }
        if (row.candidates == 0 || row.candidates > std::numeric_limits<std::uint16_t>::max()) {
            throw invalid_sets("candidate set " + std::to_string(s) + " counts " +
                               std::to_string(row.candidates) + " candidates");
        }
    }
}

std::size_t
CandidateSetWriter::Hash::operator()(const std::vector<QueryEdge>& targets) const noexcept {
    static_assert(std::has_unique_object_representations_v<QueryEdge>);
    return static_cast<std::size_t>(core::hash64(std::string_view(
        reinterpret_cast<const char*>(targets.data()), targets.size() * sizeof(QueryEdge))));
}

std::vector<QueryEdge> CandidateSetWriter::add(std::uint32_t source,
                                               std::vector<QueryEdge> candidates) {
    const auto group = [&](const QueryEdge& e) {
        return std::tuple{names_[e.node], e.kind, e.provenance, e.candidates};
    };
    std::ranges::stable_sort(candidates, {}, group); // within one, still in the graph's order
    std::vector<QueryEdge> named;
    for (auto first = candidates.begin(); first != candidates.end();) {
        const auto last = std::find_if(
            first, candidates.end(), [&](const QueryEdge& e) { return group(e) != group(*first); });
        const auto next = static_cast<std::uint32_t>(sets_.size());
        const auto [known, added] = ids_.try_emplace(std::vector<QueryEdge>(first, last), next);
        if (added) {
            sets_.push_back({&known->first, {}});
        }
        sets_[known->second].sources.push_back(source);
        edges_ += known->first.size();
        named.push_back({.node = known->second, .kind = EdgeRecords::names_set});
        first = last;
    }
    std::ranges::sort(named, {}, &QueryEdge::node);
    return named;
}

std::vector<CandidateSetWriter::Membership> CandidateSetWriter::memberships() const {
    std::vector<Membership> out;
    for (std::uint32_t s = 0; s < sets_.size(); ++s) {
        for (const QueryEdge& target : *sets_[s].targets) {
            out.push_back({target.node, s});
        }
    }
    std::ranges::sort(out);
    return out;
}

CandidateSetWriter::Packed CandidateSetWriter::finish() const {
    Packed out;
    std::array<std::vector<QueryEdge>, 2> members;
    const auto end_of = [&] {
        for (const auto& side : members) {
            if (side.size() > std::numeric_limits<std::uint32_t>::max()) {
                throw invalid_sets("the members of the candidate sets do not fit their rows");
            }
        }
        return std::array{static_cast<std::uint32_t>(members[out_side].size()),
                          static_cast<std::uint32_t>(members[in_side].size())};
    };
    for (const Set& set : sets_) {
        const QueryEdge& like = set.targets->front();
        out.rows.push_back({end_of(), like.candidates});
        for (QueryEdge target : *set.targets) {
            target.candidates = 0; // the row says it once
            members[out_side].push_back(target);
        }
        for (const auto source : set.sources) {
            members[in_side].push_back(
                {.node = source, .kind = like.kind, .provenance = like.provenance});
        }
    }
    out.rows.push_back({end_of(), 0});
    for (const EdgeSide side : {out_side, in_side}) {
        out.members[side] = EdgeRecords::pack(members[side]);
    }
    return out;
}

} // namespace ulsp::indexer
