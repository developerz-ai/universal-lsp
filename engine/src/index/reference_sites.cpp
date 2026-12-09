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
    return kind != EdgeKind::contains && kind != EdgeKind::co_changes;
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
    for (std::size_t i = 0; i < facts.refs.size(); ++i) {
        if (facts.str(facts.refs.name[i]) != name ||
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
    for (const QueryEdge& e : snap.graph().in(node)) {
        if (!is_dependency(e.kind) || !sources.insert(e.node).second) {
            continue;
        }
        // A source that also reaches another symbol of this name cannot say which one a site means.
        bool ambiguous = false;
        for (const QueryEdge& o : snap.graph().out(e.node)) {
            const NodeRef& other = snap.graph().ref(o.node);
            ambiguous = ambiguous ||
                        (other.row != kNoIndex && o.node != node && table.name(other.row) == name);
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
