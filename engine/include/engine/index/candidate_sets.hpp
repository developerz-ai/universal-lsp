// The candidate edges of a checkpoint, each distinct set of candidates stored once.
//
// Whoever uses a name that 24 classes define has a candidate edge to each of the 24, and
// a common name has thousands of users. As edges that is users times definitions, in both
// directions: on django 258,000 of 415,000 edges, which are 3,700 different sets. A set
// has its targets once and its sources once, and in either direction the records of a
// node name the sets it is in (EdgeRecords::names_set). QueryGraph puts the edges back
// when a node is read.
#ifndef ULSP_ENGINE_INDEX_CANDIDATE_SETS_HPP
#define ULSP_ENGINE_INDEX_CANDIDATE_SETS_HPP

#include "engine/index/query_edge.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace ulsp::indexer {

/// Which way a node's edges are read, and so which end of a set they lead to.
enum EdgeSide : std::uint8_t { out_side = 0, in_side = 1 };

/// The sets, over a checkpoint's mapped bytes or a writer's buffers.
struct CandidateSets {
    /// One a set, and one more where the last one ends.
    struct Row {
        /// Where its members begin on each side: its targets, its sources.
        std::array<std::uint32_t, 2> first{};
        /// What each of its edges says of the reference: how many it could mean.
        std::uint32_t candidates = 0;
    };

    std::span<const Row> rows;
    /// By side: every set's targets, every set's sources, each an edge to that member.
    std::array<EdgeRecords, 2> members;

    std::size_t size() const noexcept { return rows.empty() ? 0 : rows.size() - 1; }

    std::size_t size(std::uint32_t set, EdgeSide side) const noexcept {
        return rows[std::size_t{set} + 1].first[side] - rows[set].first[side];
    }

    /// Adds the edges of a node in `set` to `edges`.
    void append(std::uint32_t set, EdgeSide side, std::vector<QueryEdge>& edges) const;

    /// Throws InvariantError unless every row's members are in order and in bounds.
    void check_rows() const;
};

/// Collects a graph's sets for a checkpoint: those another one stored, and whatever the nodes
/// that changed since are sources of.
class CandidateSetWriter {
public:
    /// `names`: what each node is called, by node. The candidates of one reference share
    /// it, and nothing else tells those of two references of one source apart.
    /// `stored`: whose sets go on, with every source that does not leave().
    explicit CandidateSetWriter(std::span<const std::uint32_t> names, CandidateSets stored = {});

    /// `source` was in the stored sets that `records`, its own, name. Before it is added again.
    void leave(std::uint32_t source, const EdgeRecords& records);

    /// The candidate edges out of `source`, in the graph's order, as the sets it is a
    /// source of, ascending. One set has one name, kind, provenance and count.
    std::vector<QueryEdge> add(std::uint32_t source, std::vector<QueryEdge> candidates);

    // ---- once every source that changed has left and was added

    /// Gives the sets that have a source the numbers they are stored under, in the order add()
    /// numbered them.
    void number();

    /// The number of a set of add()'s or of the stored ones; nullopt when it has no source.
    std::optional<std::uint32_t> number_of(std::uint32_t set) const {
        return numbers_[set] == no_number ? std::nullopt : std::optional(numbers_[set]);
    }

    struct Membership {
        std::uint32_t node = 0;
        std::uint32_t set = 0; // as add() numbered it

        friend auto operator<=>(const Membership&, const Membership&) = default;
    };

    /// The sets each node is a target of, but for the stored ones: by node, then by set.
    std::vector<Membership> memberships() const;

    /// The edges in all sets: what a walk of the graph has to come to.
    std::uint64_t edges() const;

    struct Packed {
        std::vector<CandidateSets::Row> rows;
        std::array<std::string, 2> members;
    };

    Packed finish() const;

private:
    static constexpr std::uint32_t no_number = std::numeric_limits<std::uint32_t>::max();

    struct Hash {
        std::size_t operator()(const std::vector<QueryEdge>& targets) const noexcept;
    };

    struct Set {
        /// The key in `ids_`: a node of an unordered_map stays where it is.
        const std::vector<QueryEdge>* targets = nullptr;
        std::vector<std::uint32_t> sources;
    };

    std::vector<QueryEdge> targets_of(std::uint32_t set) const;
    std::vector<std::uint32_t> sources_of(std::uint32_t set) const;
    std::size_t source_count(std::uint32_t set) const;
    std::uint32_t set_of(std::vector<QueryEdge> targets);

    std::span<const std::uint32_t> names_;
    CandidateSets stored_;
    /// Of the stored sets, by set: the sources that left and those that came.
    std::vector<std::uint32_t> left_;
    std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> came_;
    std::vector<bool> gone_; // by node: it left the sets it was in
    /// The stored sets by what they hold, once one has to be looked for.
    bool stored_known_ = false;
    std::unordered_map<std::vector<QueryEdge>, std::uint32_t, Hash> ids_;
    std::vector<Set> added_; // numbered after the stored ones
    std::vector<std::uint32_t> numbers_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_CANDIDATE_SETS_HPP
