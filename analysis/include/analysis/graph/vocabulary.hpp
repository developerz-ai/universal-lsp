// The code vocabulary, translated into graph-lite tags. graph-lite sees only
// opaque uint64 tags; what a tag MEANS lives here and nowhere else
// (docs/architecture/graph-lite-boundary.md).
//
// Tags are fixed numbers, not hashes, and the cache stores them: a renumbered
// kind needs a new cache::ulix_format.
//
// Provenance (ADR 0010) is part of every node's and edge's tag, and so is an
// edge's candidate count: an agent must be able to tell an edge the resolver
// proved from one it guessed, and a property record per edge would cost more
// than the edge itself.
#ifndef ULSP_ANALYSIS_GRAPH_VOCABULARY_HPP
#define ULSP_ANALYSIS_GRAPH_VOCABULARY_HPP

#include "analysis/extract/vocabulary.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace ulsp::analysis::graph {

/// A file, or a definition: then the definition's own kind (extract::DefKind), under
/// the same name.
enum class NodeKind : std::uint8_t {
    file,
    module,
    class_,
    struct_,
    interface,
    enum_,
    type,
    function,
    method,
    enum_member,
    constant,
    variable,
    field,
    macro,
    section,
    route,
};

enum class EdgeKind : std::uint8_t {
    contains,
    calls,
    calls_candidate,
    references,
    references_candidate,
    reads,
    reads_candidate,
    writes,
    writes_candidate,
    imports,
    exports,
    extends,
    extends_candidate,
    implements,
    overrides,
    instantiates,
    instantiates_candidate,
    /// A class -> the class of a member that a framework makes in it (Rails' `belongs_to`).
    type_of,
    returns,
    decorates,
    decorates_candidate,
    tests,
    mentions,
    co_changes,
    /// A C/C++ function's one definition -> each declaration of it: one entity.
    /// Calls land on either end; queries merge them (indexer::entity).
    defines,
};

inline constexpr EdgeKind kLastEdgeKind = EdgeKind::defines;

enum class Provenance : std::uint8_t {
    /// Proven by a declared rule: local scope, an import, the same module.
    resolved,
    /// The only definition of that name in the workspace.
    name_unique,
    /// A guess: a candidate edge, or a receiver typed from a lexical hint. A candidate edge that
    /// is `resolved` is one of a closed set (means_one_of).
    heuristic,
    /// Bridged from a convention (test → subject), never from a reference.
    synthesized,
};

std::string_view to_string(NodeKind kind) noexcept;
std::string_view to_string(EdgeKind kind) noexcept;
std::string_view to_string(Provenance provenance) noexcept;

struct NodeTag {
    NodeKind kind = NodeKind::file;
    Provenance provenance = Provenance::resolved;

    friend constexpr bool operator==(NodeTag, NodeTag) noexcept = default;
};

struct EdgeTag {
    EdgeKind kind = EdgeKind::contains;
    Provenance provenance = Provenance::resolved;
    /// Candidate count of a `*_candidate` edge; 0 on a certain edge.
    std::uint32_t candidates = 0;

    friend constexpr bool operator==(EdgeTag, EdgeTag) noexcept = default;
};

std::uint64_t tag(NodeTag node) noexcept;
/// Throws InvariantError for a candidate count over 0xffff (ADR 0010 caps it at 32).
std::uint64_t tag(EdgeTag edge);
/// The inverse of tag(); nullopt for a tag this vocabulary never issued.
std::optional<NodeTag> node_tag(std::uint64_t tag) noexcept;
std::optional<EdgeTag> edge_tag(std::uint64_t tag) noexcept;

/// The node kind an extracted definition becomes.
NodeKind node_kind(extract::DefKind kind) noexcept;
/// The inverse of node_kind(DefKind): nullopt for `file`.
std::optional<extract::DefKind> def_kind(NodeKind kind) noexcept;
/// extract::names_type and extract::callable of a node; a file is neither.
bool names_type(NodeKind kind) noexcept;
bool callable(NodeKind kind) noexcept;

/// The certain edge a reference context becomes; nullopt for `import`
/// (imports are file → file edges, not reference edges).
std::optional<EdgeKind> edge_kind(extract::RefContext context) noexcept;

/// `calls` → `calls_candidate` (ADR 0010). Throws InvariantError for a kind
/// with no candidate twin.
EdgeKind candidate_of(EdgeKind certain);

bool is_candidate(EdgeKind kind) noexcept;

/// `calls_candidate` → `calls`; a kind that is no candidate is itself.
EdgeKind certain_of(EdgeKind kind) noexcept;

/// Whether the candidates are a closed set: the lookup proved the scope they are in, and could not
/// choose. The reference means one of them, whichever, as a call of an overloaded method does
/// where the type of the receiver is known. That of any other candidate edge may mean none: all
/// they have is the name.
bool means_one_of(EdgeKind kind, Provenance provenance) noexcept;

/// What an answer gives as an edge's provenance: a candidate is a guess in every one,
/// means_one_of() or not.
Provenance told_provenance(EdgeKind kind, Provenance provenance) noexcept;

/// `calls`, `instantiates` and their candidates: what "callers" and "callees" count.
/// `new Till(3)` runs code of Till, as `Till(3)` does where no `new` is written. A trait
/// implemented, a type named, a value read are relations of their own kind, never calls.
bool is_call(EdgeKind kind) noexcept;

} // namespace ulsp::analysis::graph

#endif // ULSP_ANALYSIS_GRAPH_VOCABULARY_HPP
