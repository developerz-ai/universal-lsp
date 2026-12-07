// What resolution produces, in code vocabulary: references between
// definitions of workspace files. The materializer turns these into graph
// edges; nothing here knows a graph id.
#ifndef ULSP_ANALYSIS_RESOLVE_TYPES_HPP
#define ULSP_ANALYSIS_RESOLVE_TYPES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/graph/vocabulary.hpp"

#include <cstdint>
#include <limits>

namespace ulsp::analysis::resolve {

using FileId = std::uint32_t;

inline constexpr FileId kNoFile = std::numeric_limits<FileId>::max();

/// ADR 0010: at most this many candidates per reference; past it the
/// reference is recorded unresolved with its count, never fanned out.
inline constexpr std::uint32_t kCandidateCap = 32;

/// A definition of a file, or (def == extract::kNone) the file itself.
struct SymRef {
    FileId file = kNoFile;
    std::uint32_t def = extract::kNone;

    friend constexpr bool operator==(SymRef, SymRef) noexcept = default;
};

/// One edge a file owns. `from_def` is kNone for the file node itself.
struct ResolvedEdge {
    std::uint32_t from_def = extract::kNone;
    SymRef to;
    graph::EdgeKind kind = graph::EdgeKind::calls;
    graph::Provenance provenance = graph::Provenance::resolved;
    /// Candidate count for a `*_candidate` edge; 0 on a certain edge.
    std::uint32_t candidates = 0;

    friend constexpr bool operator==(const ResolvedEdge&, const ResolvedEdge&) noexcept = default;
};

struct ResolveStats {
    /// Files whose references were (re-)resolved: the incremental-cost metric.
    std::uint64_t files_resolved = 0;
    std::uint64_t certain_edges = 0;
    std::uint64_t candidate_edges = 0;
    /// No definition by that name yet: parked, retried when one appears.
    std::uint64_t parked = 0;
    /// More than kCandidateCap candidates: recorded, not fanned out.
    std::uint64_t over_cap = 0;
    /// Bound to an import outside the workspace (std, node_modules, crates).
    std::uint64_t external = 0;
    /// Candidate definitions inspected, the linear-time guard's counter.
    std::uint64_t candidates_examined = 0;
    /// Member references resolved certain through a Tier 3 receiver type
    /// (cumulative, like candidates_examined).
    std::uint64_t typed_receivers = 0;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_RESOLVE_TYPES_HPP
