// The code vocabulary, translated into graph-lite tags. graph-lite sees only
// opaque uint64 tags and property keys; what a tag MEANS lives here and
// nowhere else (docs/architecture/graph-lite-boundary.md).
//
// Tags are fixed numbers, not hashes: they are persisted in every saved graph,
// so a tag value is a one-way door. Append new kinds at the end of an enum;
// never renumber.
//
// Provenance (ADR 0010) is a property on every node and edge: an agent must be
// able to tell an edge the resolver proved from one it guessed.
#ifndef ULSP_ANALYSIS_GRAPH_VOCABULARY_HPP
#define ULSP_ANALYSIS_GRAPH_VOCABULARY_HPP

#include "analysis/extract/vocabulary.hpp"

#include <cstdint>
#include <optional>
#include <string_view>

namespace ulsp::analysis::graph {

enum class NodeKind : std::uint8_t {
    file,
    module,
    namespace_,
    class_,
    struct_,
    interface,
    trait,
    enum_,
    enum_member,
    function,
    method,
    field,
    property,
    constant,
    variable,
    type_alias,
    route,
    test,
    doc_section,
    /// A type definition the extractor does not split further (Go `type T
    /// struct`, C `typedef`, Rust `struct`/`enum`) until plugin rules do.
    type,
    macro,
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
    type_of,
    returns,
    decorates,
    decorates_candidate,
    tests,
    mentions,
    co_changes,
};

enum class Provenance : std::uint8_t {
    /// Proven by a declared rule: local scope, an import, the same module.
    resolved,
    /// The only definition of that name in the workspace.
    name_unique,
    /// A guess: a candidate edge, or a receiver typed from a lexical hint.
    heuristic,
    /// Bridged from a convention (test → subject), never from a reference.
    synthesized,
};

/// Property keys. graph-lite stores them as plain strings.
inline constexpr const char* kProvenanceKey = "provenance";
inline constexpr const char* kCandidatesKey = "candidates";

std::string_view to_string(NodeKind kind) noexcept;
std::string_view to_string(EdgeKind kind) noexcept;
std::string_view to_string(Provenance provenance) noexcept;

std::uint64_t tag(NodeKind kind) noexcept;
std::uint64_t tag(EdgeKind kind) noexcept;
/// The inverse of tag(); nullopt for a tag this vocabulary never issued.
std::optional<NodeKind> node_kind_from_tag(std::uint64_t tag) noexcept;
std::optional<EdgeKind> edge_kind_from_tag(std::uint64_t tag) noexcept;

/// The node kind an extracted definition becomes.
NodeKind node_kind(extract::DefKind kind) noexcept;
/// The inverse of node_kind(DefKind): nullopt for a kind no definition becomes.
std::optional<extract::DefKind> def_kind(NodeKind kind) noexcept;

/// The certain edge a reference context becomes; nullopt for `import`
/// (imports are file → file edges, not reference edges).
std::optional<EdgeKind> edge_kind(extract::RefContext context) noexcept;

/// `calls` → `calls_candidate` (ADR 0010). Throws InvariantError for a kind
/// with no candidate twin.
EdgeKind candidate_of(EdgeKind certain);

bool is_candidate(EdgeKind kind) noexcept;

/// `calls` or `calls_candidate`: what "callers" and "callees" count. A trait
/// implemented, a type named, a value read are relations of their own kind,
/// never calls.
bool is_call(EdgeKind kind) noexcept;

} // namespace ulsp::analysis::graph

#endif // ULSP_ANALYSIS_GRAPH_VOCABULARY_HPP
