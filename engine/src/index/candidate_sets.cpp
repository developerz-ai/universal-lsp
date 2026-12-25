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

CandidateSetWriter::CandidateSetWriter(std::span<const std::uint32_t> names, CandidateSets stored)
    : names_(names), stored_(stored), left_(stored.size(), 0), gone_(names.size(), false) {}

std::vector<QueryEdge> CandidateSetWriter::targets_of(std::uint32_t set) const {
    if (set >= stored_.size()) {
        return *added_[set - stored_.size()].targets;
    }
    std::vector<QueryEdge> targets;
    stored_.append(set, out_side, targets);
    return targets;
}

std::vector<std::uint32_t> CandidateSetWriter::sources_of(std::uint32_t set) const {
    if (set >= stored_.size()) {
        return added_[set - stored_.size()].sources;
    }
    std::vector<std::uint32_t> sources;
    for (const QueryEdge source : stored_.members[in_side].subspan(stored_.rows[set].first[in_side],
                                                                   stored_.size(set, in_side))) {
        if (!gone_[source.node]) {
            sources.push_back(source.node);
        }
    }
    if (const auto came = came_.find(set); came != came_.end()) {
        sources.insert(sources.end(), came->second.begin(), came->second.end());
        std::ranges::sort(sources);
    }
    return sources;
}

std::size_t CandidateSetWriter::source_count(std::uint32_t set) const {
    if (set >= stored_.size()) {
        return added_[set - stored_.size()].sources.size();
    }
    const auto came = came_.find(set);
    return stored_.size(set, in_side) - left_[set] +
           (came == came_.end() ? 0 : came->second.size());
}

void CandidateSetWriter::leave(std::uint32_t source, const EdgeRecords& records) {
    gone_.at(source) = true;
    for (const QueryEdge record : records) {
        if (record.kind == EdgeRecords::names_set) {
            ++left_.at(record.node);
        }
    }
}

std::uint32_t CandidateSetWriter::set_of(std::vector<QueryEdge> targets) {
    if (!stored_known_) {
        stored_known_ = true;
        for (std::uint32_t set = 0; set < stored_.size(); ++set) {
            ids_.try_emplace(targets_of(set), set);
        }
    }
    const auto next = static_cast<std::uint32_t>(stored_.size() + added_.size());
    const auto [known, added] = ids_.try_emplace(std::move(targets), next);
    if (added) {
        added_.push_back({&known->first, {}});
    }
    return known->second;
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
        const auto set = set_of(std::vector<QueryEdge>(first, last));
        auto& sources = set < stored_.size() ? came_[set] : added_[set - stored_.size()].sources;
        sources.push_back(source);
        named.push_back({.node = set, .kind = EdgeRecords::names_set});
        first = last;
    }
    std::ranges::sort(named, {}, &QueryEdge::node);
    return named;
}

void CandidateSetWriter::number() {
    numbers_.clear();
    std::uint32_t next = 0;
    for (std::uint32_t set = 0; set < stored_.size() + added_.size(); ++set) {
        numbers_.push_back(source_count(set) == 0 ? no_number : next++);
    }
}

std::vector<CandidateSetWriter::Membership> CandidateSetWriter::memberships() const {
    std::vector<Membership> out;
    for (std::uint32_t s = 0; s < added_.size(); ++s) {
        for (const QueryEdge& target : *added_[s].targets) {
            out.push_back({target.node, static_cast<std::uint32_t>(stored_.size()) + s});
        }
    }
    std::ranges::sort(out);
    return out;
}

std::uint64_t CandidateSetWriter::edges() const {
    std::uint64_t edges = 0;
    for (std::uint32_t set = 0; set < stored_.size() + added_.size(); ++set) {
        const auto targets = set < stored_.size() ? stored_.size(set, out_side)
                                                  : added_[set - stored_.size()].targets->size();
        edges += std::uint64_t{targets} * source_count(set);
    }
    return edges;
}

CandidateSetWriter::Packed CandidateSetWriter::finish() const {
    if (numbers_.size() != stored_.size() + added_.size()) {
        throw core::InvariantError("indexer::CandidateSetWriter::finish",
                                   std::to_string(numbers_.size()) + " of " +
                                       std::to_string(stored_.size() + added_.size()) +
                                       " sets have a number",
                                   "call number() after the last add()");
    }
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
    for (std::uint32_t set = 0; set < numbers_.size(); ++set) {
        if (numbers_[set] == no_number) {
            continue;
        }
        const auto targets = targets_of(set);
        const QueryEdge like = targets.front();
        out.rows.push_back({end_of(), like.candidates});
        for (QueryEdge target : targets) {
            target.candidates = 0; // the row says it once
            members[out_side].push_back(target);
        }
        for (const auto source : sources_of(set)) {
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
