#include "analysis/graph/vocabulary.hpp"

#include "engine/core/error.hpp"

#include <array>
#include <cstddef>
#include <string>

namespace ulsp::analysis::graph {
namespace {

// A tag's low 16 bits are its kind: node kinds in [kNodeBase, kNodeBase + 256),
// edge kinds in [kEdgeBase, kEdgeBase + 256), so a node tag can never be
// mistaken for an edge tag when a graph is inspected by hand, and 0 stays
// unused. Bits 16..23 hold the provenance, bits 24..39 an edge's candidate count.
constexpr std::uint64_t kNodeBase = 0x100;
constexpr std::uint64_t kEdgeBase = 0x200;
constexpr unsigned kProvenanceShift = 16;
constexpr unsigned kCandidatesShift = 24;
constexpr std::uint64_t kCandidatesMax = 0xffff;

std::optional<Provenance> provenance_of(std::uint64_t tag) noexcept {
    const auto p = (tag >> kProvenanceShift) & 0xffU;
    if (p > static_cast<std::uint64_t>(Provenance::synthesized)) {
        return std::nullopt;
    }
    return static_cast<Provenance>(p);
}

// `file`, then one per kind of definition.
constexpr std::size_t kNodeKinds = plugin::definition_kind_names.size() + 1;
static_assert(kNodeKinds == static_cast<std::size_t>(NodeKind::route) + 1);

constexpr std::array kEdgeNames{
    std::string_view{"contains"},
    std::string_view{"calls"},
    std::string_view{"calls_candidate"},
    std::string_view{"references"},
    std::string_view{"references_candidate"},
    std::string_view{"reads"},
    std::string_view{"reads_candidate"},
    std::string_view{"writes"},
    std::string_view{"writes_candidate"},
    std::string_view{"imports"},
    std::string_view{"exports"},
    std::string_view{"extends"},
    std::string_view{"extends_candidate"},
    std::string_view{"implements"},
    std::string_view{"overrides"},
    std::string_view{"instantiates"},
    std::string_view{"instantiates_candidate"},
    std::string_view{"type_of"},
    std::string_view{"returns"},
    std::string_view{"decorates"},
    std::string_view{"decorates_candidate"},
    std::string_view{"tests"},
    std::string_view{"mentions"},
    std::string_view{"co_changes"},
    std::string_view{"defines"},
};
static_assert(kEdgeNames.size() == static_cast<std::size_t>(kLastEdgeKind) + 1);

} // namespace

std::string_view to_string(NodeKind kind) noexcept {
    const auto definition = def_kind(kind);
    return definition ? extract::to_string(*definition) : "file";
}

std::string_view to_string(EdgeKind kind) noexcept {
    return kEdgeNames.at(static_cast<std::size_t>(kind));
}

std::string_view to_string(Provenance provenance) noexcept {
    switch (provenance) {
    case Provenance::resolved:
        return "resolved";
    case Provenance::name_unique:
        return "name_unique";
    case Provenance::heuristic:
        return "heuristic";
    case Provenance::synthesized:
        return "synthesized";
    }
    return "?";
}

std::uint64_t tag(NodeTag node) noexcept {
    return kNodeBase + static_cast<std::uint64_t>(node.kind) +
           (static_cast<std::uint64_t>(node.provenance) << kProvenanceShift);
}

std::uint64_t tag(EdgeTag edge) {
    if (edge.candidates > kCandidatesMax) {
        throw core::InvariantError(
            "graph::tag", std::to_string(edge.candidates) + " candidates do not fit an edge tag",
            "cap candidates at resolve::kCandidateCap (ADR 0010)");
    }
    return kEdgeBase + static_cast<std::uint64_t>(edge.kind) +
           (static_cast<std::uint64_t>(edge.provenance) << kProvenanceShift) +
           (std::uint64_t{edge.candidates} << kCandidatesShift);
}

std::optional<NodeTag> node_tag(std::uint64_t tag) noexcept {
    const auto kind = tag & 0xffffU;
    const auto provenance = provenance_of(tag);
    if (kind < kNodeBase || kind >= kNodeBase + kNodeKinds || !provenance ||
        (tag >> kCandidatesShift) != 0) {
        return std::nullopt;
    }
    return NodeTag{.kind = static_cast<NodeKind>(kind - kNodeBase), .provenance = *provenance};
}

std::optional<EdgeTag> edge_tag(std::uint64_t tag) noexcept {
    const auto kind = tag & 0xffffU;
    const auto provenance = provenance_of(tag);
    const auto candidates = tag >> kCandidatesShift;
    if (kind < kEdgeBase || kind >= kEdgeBase + kEdgeNames.size() || !provenance ||
        candidates > kCandidatesMax) {
        return std::nullopt;
    }
    return EdgeTag{.kind = static_cast<EdgeKind>(kind - kEdgeBase),
                   .provenance = *provenance,
                   .candidates = static_cast<std::uint32_t>(candidates)};
}

NodeKind node_kind(extract::DefKind kind) noexcept {
    switch (kind) {
    case extract::DefKind::module:
        return NodeKind::module;
    case extract::DefKind::class_:
        return NodeKind::class_;
    case extract::DefKind::struct_:
        return NodeKind::struct_;
    case extract::DefKind::interface:
        return NodeKind::interface;
    case extract::DefKind::enum_:
        return NodeKind::enum_;
    case extract::DefKind::type:
        return NodeKind::type;
    case extract::DefKind::function:
        return NodeKind::function;
    case extract::DefKind::method:
        return NodeKind::method;
    case extract::DefKind::enum_member:
        return NodeKind::enum_member;
    case extract::DefKind::constant:
        return NodeKind::constant;
    case extract::DefKind::variable:
        return NodeKind::variable;
    case extract::DefKind::field:
        return NodeKind::field;
    case extract::DefKind::macro:
        return NodeKind::macro;
    case extract::DefKind::section:
        return NodeKind::section;
    case extract::DefKind::route:
        return NodeKind::route;
    }
    return NodeKind::variable;
}

std::optional<extract::DefKind> def_kind(NodeKind kind) noexcept {
    // node_kind() read backwards, once: a walk over the graph asks for every node it meets.
    static const auto of = [] {
        std::array<std::optional<extract::DefKind>, kNodeKinds> all{};
        for (std::size_t i = 0; i < plugin::definition_kind_names.size(); ++i) {
            const auto d = static_cast<extract::DefKind>(i);
            all[static_cast<std::size_t>(node_kind(d))] = d;
        }
        return all;
    }();
    const auto at = static_cast<std::size_t>(kind);
    return at < of.size() ? of[at] : std::nullopt;
}

bool names_type(NodeKind kind) noexcept {
    const auto definition = def_kind(kind);
    return definition && extract::names_type(*definition);
}

bool callable(NodeKind kind) noexcept {
    const auto definition = def_kind(kind);
    return definition && extract::callable(*definition);
}

std::optional<EdgeKind> edge_kind(extract::RefContext context) noexcept {
    switch (context) {
    case extract::RefContext::call:
        return EdgeKind::calls;
    case extract::RefContext::read:
        return EdgeKind::reads;
    case extract::RefContext::write:
        return EdgeKind::writes;
    case extract::RefContext::type:
    case extract::RefContext::constant:
    case extract::RefContext::macro:
        return EdgeKind::references;
    case extract::RefContext::inherit:
        return EdgeKind::extends;
    case extract::RefContext::instantiate:
        return EdgeKind::instantiates;
    case extract::RefContext::decorate:
        return EdgeKind::decorates;
    case extract::RefContext::association:
        return EdgeKind::type_of;
    case extract::RefContext::import:
        break;
    }
    return std::nullopt;
}

EdgeKind candidate_of(EdgeKind certain) {
    switch (certain) {
    case EdgeKind::calls:
        return EdgeKind::calls_candidate;
    case EdgeKind::references:
    case EdgeKind::type_of: // a guess at what a member holds names a class, and no more
        return EdgeKind::references_candidate;
    case EdgeKind::reads:
        return EdgeKind::reads_candidate;
    case EdgeKind::writes:
        return EdgeKind::writes_candidate;
    case EdgeKind::extends:
        return EdgeKind::extends_candidate;
    case EdgeKind::instantiates:
        return EdgeKind::instantiates_candidate;
    case EdgeKind::decorates:
        return EdgeKind::decorates_candidate;
    default:
        break;
    }
    throw core::InvariantError("graph::candidate_of",
                               "edge kind '" + std::string(to_string(certain)) +
                                   "' has no candidate twin",
                               "only reference-resolved kinds have candidates (ADR 0010)");
}

bool is_candidate(EdgeKind kind) noexcept {
    return to_string(kind).ends_with("_candidate");
}

EdgeKind certain_of(EdgeKind kind) noexcept {
    // The enum keeps each candidate right behind its certain twin.
    return is_candidate(kind) ? static_cast<EdgeKind>(static_cast<std::uint8_t>(kind) - 1) : kind;
}

bool means_one_of(EdgeKind kind, Provenance provenance) noexcept {
    return is_candidate(kind) && provenance == Provenance::resolved;
}

Provenance told_provenance(EdgeKind kind, Provenance provenance) noexcept {
    return is_candidate(kind) ? Provenance::heuristic : provenance;
}

bool is_call(EdgeKind kind) noexcept {
    return kind == EdgeKind::calls || kind == EdgeKind::calls_candidate ||
           kind == EdgeKind::instantiates || kind == EdgeKind::instantiates_candidate;
}

} // namespace ulsp::analysis::graph
