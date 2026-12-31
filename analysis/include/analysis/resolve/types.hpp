// What resolution produces, in code vocabulary: references between
// definitions of workspace files. The materializer turns these into graph
// edges; nothing here knows a graph id.
#ifndef ULSP_ANALYSIS_RESOLVE_TYPES_HPP
#define ULSP_ANALYSIS_RESOLVE_TYPES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/graph/vocabulary.hpp"

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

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

/// A keyword label occurrence with a uniquely resolved parameter: the
/// callee's definition and its row in the callee file's FileFacts::params.
struct KeywordTarget {
    std::uint32_t reference;
    SymRef callee;
    std::uint32_t parameter;
};

/// What one reference is proven to mean, of a name whose references in its scope do not all mean
/// the same: no edge of the scope says which of them it is for. A row for each of a closed set
/// (graph::means_one_of).
struct ProvenRef {
    std::uint32_t reference = 0;
    SymRef to; // SymRef{}: nothing is proven

    friend constexpr bool operator==(const ProvenRef&, const ProvenRef&) noexcept = default;
};

/// A file's definitions took other rows: an edit above them added or removed some.
struct MovedRows {
    /// Old row -> new row; kNone for a definition that is gone.
    std::vector<std::uint32_t> to;
    /// Other files with an edge into a definition that moved.
    std::vector<FileId> readers;
};

/// One edge a file owns. `from_def` is kNone for the file node itself.
struct ResolvedEdge {
    std::uint32_t from_def = extract::kNone;
    SymRef to;
    graph::EdgeKind kind = graph::EdgeKind::calls;
    graph::Provenance provenance = graph::Provenance::resolved;
    /// Candidate count for a `*_candidate` edge (at most kCandidateCap); 0 on
    /// a certain edge.
    std::uint16_t candidates = 0;

    friend constexpr bool operator==(const ResolvedEdge&, const ResolvedEdge&) noexcept = default;
};

static_assert(sizeof(ResolvedEdge) == 16,
              "a workspace holds one per edge for as long as it is live: 16 bytes, not 20");

/// What one import statement resolved to.
struct ImportResolution {
    std::vector<FileId> targets;
    /// Names nothing in the workspace: a library or the standard library.
    bool external = false;
    /// Brings every top-level name of the targets into scope (C `#include`,
    /// Ruby `require`, Rust `::*`, Python `import *`, Java `.*`).
    bool wildcard = false;
    /// The imported name when the spec renames it (`Shape as BaseShape` ->
    /// `Shape`); empty when the bound name is the imported one.
    std::string original;
    /// The name the import binds when the statement does not say (Go: what the
    /// path calls the package, the major version of its module left out).
    std::string implicit_binding;
    /// For a named Kotlin import, the resolver retains only files declaring
    /// the fully qualified import spec, including nested declarations.
    bool declaring_only = false;
    /// Python: `targets` is what it may name, in one place or another, or a library's
    /// (PythonLead::sure). Sass: a file and a partial of one name, of which it takes neither.
    bool perhaps = false;

    friend bool operator==(const ImportResolution&, const ImportResolution&) = default;
};

/// One file's last resolution, in a form a cache can persist and hand back
/// to Resolver::restore — so a warm start re-resolves only what changed.
/// FileIds are the resolver's own; a cache that renumbers files maps them.
struct FileResolution {
    /// One per import statement of the facts.
    std::vector<ImportResolution> imports;
    std::vector<ResolvedEdge> edges;
    /// Names the resolution consulted (the reverse index's input), sorted.
    std::vector<std::string> consulted;
    std::vector<std::string> import_stems;
    std::uint32_t parked = 0;
    std::uint32_t over_cap = 0;
    std::uint32_t external = 0;

    friend bool operator==(const FileResolution&, const FileResolution&) = default;
};

struct ResolveStats {
    /// Files whose references were (re-)resolved: the incremental-cost metric.
    std::uint64_t files_resolved = 0;
    std::uint64_t certain_edges = 0;
    std::uint64_t candidate_edges = 0;
    /// No definition by that name yet: parked, retried when one appears.
    std::uint64_t parked = 0;
    /// More than kCandidateCap candidates: recorded, not fanned out. Also the references
    /// a file's time ran out before (Resolver::cut_short).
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
