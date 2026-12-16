#include "engine/index/reference_sites.hpp"

#include <algorithm>
#include <set>
#include <tuple>

namespace ulsp::indexer {
namespace {

using analysis::extract::kNone;
using analysis::extract::RefContext;
using analysis::graph::EdgeKind;
using analysis::graph::Provenance;

bool proven(const QueryEdge& edge) noexcept {
    return edge.candidates == 0 && !analysis::graph::is_candidate(edge.kind) &&
           edge.provenance == Provenance::resolved;
}

} // namespace

bool is_dependency(EdgeKind kind) noexcept {
    return kind != EdgeKind::contains && kind != EdgeKind::co_changes && kind != EdgeKind::defines;
}

std::optional<ParameterRef> keyword_parameter(const IndexSnapshot& snap, std::uint32_t file,
                                              std::uint32_t reference) {
    const auto& targets = snap.files()[file]->keyword_targets;
    const auto it = std::ranges::lower_bound(targets, reference, {}, &KeywordTarget::reference);
    if (it == targets.end() || it->reference != reference) {
        return std::nullopt;
    }
    const auto node = snap.graph().dense(it->callee_node);
    if (!node) {
        return std::nullopt;
    }
    const auto callee = snap.graph().ref(*node).file;
    const auto& record = snap.files()[callee];
    if (record->is_config() || it->parameter >= record->extracted->facts().params.size()) {
        return std::nullopt;
    }
    return ParameterRef{callee, it->parameter};
}

std::vector<ReferenceSite> parameter_sites(const IndexSnapshot& snap, ParameterRef parameter) {
    std::vector<ReferenceSite> out;
    const auto& facts = snap.files()[parameter.file]->extracted->facts();
    const auto owner = facts.params.owner[parameter.parameter];
    const auto name = facts.str(facts.params.name[parameter.parameter]);
    analysis::index::Row owner_row = kNoIndex;
    for (const auto row : snap.rows_of_file(parameter.file)) {
        if (snap.row_def(row) == owner) {
            owner_row = row;
            break;
        }
    }
    if (owner_row != kNoIndex) {
        const auto callee = snap.row_node(owner_row);
        const auto callee_id = snap.graph().id(callee);
        std::set<std::uint32_t> callers;
        for (const QueryEdge& e : snap.graph().in(callee)) {
            const NodeRef& caller = snap.graph().ref(e.node);
            if (!callers.insert(caller.file).second || snap.files()[caller.file]->is_config()) {
                continue;
            }
            const auto& there = snap.files()[caller.file];
            const auto& refs = there->extracted->facts().refs;
            for (const auto& t : there->keyword_targets) {
                if (t.callee_node == callee_id && t.parameter == parameter.parameter) {
                    const auto& range = refs.range[t.reference];
                    out.push_back({caller.file, range.bytes.begin, range.bytes.end, true, e.node,
                                   range.start_line, false, true, false});
                }
            }
        }
    }
    // Reads and writes in the body: the innermost function declaring `name`
    // must be the owner, and the signature (defaults) evaluates outside it. A
    // nested function that assigns `name` binds its own local (without
    // `nonlocal`, which the facts do not record): its uses are not the owner's.
    const auto signature = facts.defs.signature[owner];
    const auto uses = [&](std::uint32_t i) {
        const auto context = facts.refs.context[i];
        return (context == RefContext::read || context == RefContext::write) &&
               facts.refs.keyword_owner(i) == nullptr && facts.str(facts.refs.name[i]) == name;
    };
    std::set<std::uint32_t> assigning; // scopes with an assignment to `name`
    for (std::uint32_t i = 0; i < facts.refs.size(); ++i) {
        if (uses(i) && facts.refs.context[i] == RefContext::write) {
            assigning.insert(facts.refs.enclosing[i]);
        }
    }
    for (std::uint32_t i = 0; i < facts.refs.size(); ++i) {
        const auto& range = facts.refs.range[i];
        if (!uses(i) ||
            (signature.begin <= range.bytes.begin && range.bytes.end <= signature.end)) {
            continue;
        }
        auto scope = facts.refs.enclosing[i];
        while (scope != kNone && !assigning.contains(scope) &&
               facts.parameter(scope, name) == kNone) {
            scope = facts.defs.parent[scope];
        }
        if (scope == owner) {
            const auto source =
                owner_row == kNoIndex ? snap.file_node(parameter.file) : snap.row_node(owner_row);
            out.push_back({parameter.file, range.bytes.begin, range.bytes.end, true, source,
                           range.start_line, false, false,
                           facts.refs.context[i] == RefContext::write});
        }
    }
    std::ranges::sort(out, {}, [](const ReferenceSite& s) { return std::tie(s.file, s.begin); });
    return out;
}

void sites_in_source(const IndexSnapshot& snap, std::uint32_t source, std::string_view name,
                     bool certain, std::vector<ReferenceSite>& out) {
    const NodeRef& ref = snap.graph().ref(source);
    const auto& record = snap.files()[ref.file];
    if (record->is_config()) {
        return;
    }
    const auto& facts = record->extracted->facts();
    const std::uint32_t scope = ref.row == kNoIndex ? kNone : snap.row_def(ref.row);
    for (std::uint32_t i = 0; i < facts.refs.size(); ++i) {
        // A keyword label names a parameter, never a symbol of its own name.
        if (facts.str(facts.refs.name[i]) != name || facts.refs.keyword_owner(i) != nullptr ||
            (facts.refs.enclosing[i] != scope && facts.refs.context[i] != RefContext::import)) {
            continue;
        }
        const auto span = facts.refs.range[i].bytes;
        out.push_back({ref.file, span.begin, span.end, certain, source,
                       facts.refs.range[i].start_line,
                       facts.refs.context[i] == RefContext::import});
    }
}

std::vector<ReferenceSite> reference_sites(const IndexSnapshot& snap, std::uint32_t node) {
    const NodeRef& subject = snap.graph().ref(node);
    if (subject.row == kNoIndex) {
        return {}; // a file is imported, not referenced by name
    }
    const auto& table = snap.symbols();
    const std::string_view name = table.name(subject.row);
    std::vector<ReferenceSite> sites;
    std::set<std::uint32_t> sources;
    const auto entity = snap.graph().entity(node);
    for (const QueryEdge& e : snap.graph().entity_in(node)) {
        if (!is_dependency(e.kind) || !sources.insert(e.node).second) {
            continue;
        }
        // A source that also reaches another symbol of this name cannot say which one a site means.
        bool ambiguous = false;
        for (const QueryEdge& o : snap.graph().out(e.node)) {
            const NodeRef& other = snap.graph().ref(o.node);
            ambiguous = ambiguous || (other.row != kNoIndex && is_dependency(o.kind) &&
                                      std::ranges::find(entity, o.node) == entity.end() &&
                                      table.name(other.row) == name);
        }
        sites_in_source(snap, e.node, name, proven(e) && !ambiguous, sites);
    }
    std::sort(sites.begin(), sites.end(), [](const ReferenceSite& a, const ReferenceSite& b) {
        return std::tie(a.file, a.begin, a.certain) < std::tie(b.file, b.begin, b.certain);
    });
    sites.erase(std::unique(sites.begin(), sites.end(),
                            [](const ReferenceSite& a, const ReferenceSite& b) {
                                return a.file == b.file && a.begin == b.begin;
                            }),
                sites.end());
    return sites;
}

} // namespace ulsp::indexer
