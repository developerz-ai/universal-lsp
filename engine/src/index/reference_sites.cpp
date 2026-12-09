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

analysis::index::Row keyword_callee(const IndexSnapshot& snap, std::uint32_t source,
                                    const analysis::extract::FileFacts& facts, std::uint32_t call) {
    if (call == kNone) {
        return kNoIndex;
    }
    const auto name = facts.str(facts.refs.name[call]);
    auto callee = kNoIndex;
    for (const auto& edge : snap.graph().out(source)) {
        const auto row = snap.graph().ref(edge.node).row;
        if (!analysis::graph::is_call(edge.kind) || row == kNoIndex ||
            snap.symbols().name(row) != name) {
            continue;
        }
        if (callee != kNoIndex && callee != row) {
            return kNoIndex;
        }
        callee = row;
    }
    return callee;
}

void sites_in_source(const IndexSnapshot& snap, std::uint32_t source, std::string_view name,
                     bool certain, std::vector<ReferenceSite>& out, analysis::index::Row target) {
    const NodeRef& ref = snap.graph().ref(source);
    const auto& record = snap.files()[ref.file];
    if (record->is_config()) {
        return;
    }
    const auto& facts = record->extracted->facts();
    const std::uint32_t scope = ref.row == kNoIndex ? kNone : snap.row_def(ref.row);
    auto parameter_owner = kNoIndex;
    if (target != kNoIndex) {
        const auto& target_record = snap.files()[snap.row_file(target)];
        if (!target_record->is_config() &&
            std::ranges::binary_search(target_record->extracted->facts().defs.keyword_parameters,
                                       snap.row_def(target))) {
            parameter_owner = snap.symbols().parent[target];
        }
    }
    bool in_parameter_scope = false;
    if (parameter_owner != kNoIndex) {
        for (auto row = ref.row; row != kNoIndex; row = snap.symbols().parent[row]) {
            if (row == parameter_owner) {
                in_parameter_scope = true;
                break;
            }
        }
    }
    for (std::uint32_t i = 0; i < facts.refs.size(); ++i) {
        if (facts.str(facts.refs.name[i]) != name ||
            (facts.refs.enclosing[i] != scope && facts.refs.context[i] != RefContext::import)) {
            continue;
        }
        const auto* call = facts.refs.keyword_owner(i);
        if (call != nullptr) {
            if (parameter_owner == kNoIndex ||
                keyword_callee(snap, source, facts, *call) != parameter_owner) {
                continue;
            }
        } else if (parameter_owner != kNoIndex && !in_parameter_scope) {
            continue;
        }
        const bool site_certain =
            call == nullptr
                ? certain
                : std::ranges::any_of(snap.graph().out(source), [&](const QueryEdge& e) {
                      return snap.graph().ref(e.node).row == target && proven(e);
                  });
        const auto span = facts.refs.range[i].bytes;
        out.push_back({ref.file, span.begin, span.end, site_certain, source,
                       facts.refs.range[i].start_line, facts.refs.context[i] == RefContext::import,
                       call != nullptr});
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
        sites_in_source(snap, e.node, name, proven(e) && !ambiguous, sites, subject.row);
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
