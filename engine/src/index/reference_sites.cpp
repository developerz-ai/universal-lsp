#include "engine/index/reference_sites.hpp"

#include "engine/index/queries.hpp"
#include "engine/index/whole_sets.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <tuple>

namespace ulsp::indexer {

using analysis::extract::kNone;
using analysis::extract::RefContext;
using analysis::graph::EdgeKind;

analysis::extract::Span identifier_in(std::string_view text, analysis::extract::Span span,
                                      std::string_view name) {
    if (span.end > text.size() || span.begin > span.end || name.empty()) {
        return span;
    }
    const auto at = text.substr(span.begin, span.end - span.begin).rfind(name);
    if (at == std::string_view::npos) {
        return span;
    }
    const auto begin = span.begin + static_cast<std::uint32_t>(at);
    return {begin, begin + static_cast<std::uint32_t>(name.size())};
}

bool is_dependency(EdgeKind kind) noexcept {
    return kind != EdgeKind::contains && kind != EdgeKind::co_changes &&
           kind != EdgeKind::defines && kind != EdgeKind::overrides;
}

std::optional<ParameterRef> keyword_parameter(const IndexSnapshot& snap, std::uint32_t file,
                                              std::uint32_t reference) {
    const auto& targets = snap.files()[file]->resolved.keyword_targets;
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
            for (const auto& t : there->resolved.keyword_targets) {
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

/// Whether reference `i` is written `name`: `total` in `till.total = 1` is of Ruby's `total=`.
static bool spells(const analysis::extract::FileFacts& facts, std::uint32_t i,
                   std::string_view name) {
    const auto written = facts.str(facts.refs.name[i]);
    return written == name ||
           (facts.refs.context[i] == RefContext::write && facts.refs.receiver[i].length != 0 &&
            name.size() == written.size() + 1 && name.ends_with('=') && name.starts_with(written));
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
        if (!spells(facts, i, name) || facts.refs.keyword_owner(i) != nullptr ||
            (facts.refs.enclosing[i] != scope && facts.refs.context[i] != RefContext::import)) {
            continue;
        }
        const auto span = facts.refs.range[i].bytes;
        out.push_back({ref.file, span.begin, span.end, certain, source,
                       facts.refs.range[i].start_line,
                       facts.refs.context[i] == RefContext::import});
    }
}

std::vector<ReferenceSite> reference_sites(const IndexSnapshot& snap, std::uint32_t node,
                                           std::span<const std::uint32_t> together,
                                           std::optional<std::span<const std::uint32_t>> only) {
    const NodeRef& subject = snap.graph().ref(node);
    if (subject.row == kNoIndex) {
        return {}; // a file is imported, not referenced by name
    }
    const auto& table = snap.symbols();
    const std::string_view name = table.name(subject.row);
    const auto* language = snap.languages().find(table.language(subject.row));
    const bool tracked = language != nullptr &&
                         std::ranges::any_of(language->rules().runs,
                                             [&](const auto& rule) { return rule.target == name; });
    std::set<std::uint32_t> sources;
    const auto entity = snap.graph().entity(node);
    const auto ours = [&](std::uint32_t target) {
        return std::ranges::find(entity, target) != entity.end() ||
               std::ranges::find(together, target) != together.end();
    };
    std::vector<QueryEdge> edges;
    if (only) {
        for (const auto source : *only) {
            for (const QueryEdge& edge : snap.graph().out(source)) {
                if (ours(edge.node)) {
                    auto incoming = edge;
                    incoming.node = source;
                    edges.push_back(incoming);
                }
            }
        }
    } else {
        edges = snap.graph().entity_in(node);
        settle_together(snap, together, edges);
    }

    struct Source {
        std::uint32_t node = 0;
        bool certain = false;
        bool shared = false;
    };

    // By file, then scope: a file is read once, however many of its functions use it.
    std::map<std::uint32_t, std::map<std::uint32_t, Source>> files;
    for (const QueryEdge& e : edges) {
        if (!is_dependency(e.kind) || !sources.insert(e.node).second) {
            continue;
        }
        // A source that also reaches another symbol of this name cannot say which one a site means.
        bool ambiguous = false;
        for (const QueryEdge& o : snap.graph().out(e.node)) {
            const NodeRef& other = snap.graph().ref(o.node);
            ambiguous = ambiguous || (other.row != kNoIndex && is_dependency(o.kind) &&
                                      !ours(o.node) && table.name(other.row) == name);
        }
        const NodeRef& from = snap.graph().ref(e.node);
        const auto scope = from.row == kNoIndex ? kNone : snap.row_def(from.row);
        files[from.file][scope] = {e.node, certain(e) && !ambiguous, certain(e) && ambiguous};
    }
    std::vector<ReferenceSite> sites;
    for (const auto& [file, scopes] : files) {
        if (snap.files()[file]->is_config()) {
            continue;
        }
        // An import's name is brought in for every scope: as unsure as the least sure.
        const Source& any = std::ranges::min_element(scopes, {}, [](const auto& s) {
                                return s.second.certain;
                            })->second;
        const auto& facts = snap.files()[file]->extracted->facts();
        if (tracked && facts.language == table.language(subject.row)) {
            for (const auto& exact : snap.files()[file]->resolved.registered_calls) {
                const auto target = snap.graph().dense(exact.target_node);
                if (!target || !ours(*target) || exact.reference >= facts.refs.size()) {
                    continue;
                }
                const auto scope = scopes.find(facts.refs.enclosing[exact.reference]);
                if (scope == scopes.end()) {
                    continue;
                }
                const auto& range = facts.refs.range[exact.reference];
                const auto written = facts.str(facts.refs.name[exact.reference]);
                sites.push_back({.file = file,
                                 .begin = range.bytes.begin,
                                 .end = range.bytes.end,
                                 .certain = exact.certain,
                                 .source = scope->second.node,
                                 .line = range.start_line});
                if (written != name) {
                    sites.back().as = written;
                }
            }
        }
        for (std::uint32_t i = 0; i < facts.refs.size(); ++i) {
            // A keyword label names a parameter, never a symbol of its own name.
            if (!spells(facts, i, name) || facts.refs.keyword_owner(i) != nullptr) {
                continue;
            }
            const bool import = facts.refs.context[i] == RefContext::import;
            if (tracked && facts.language == table.language(subject.row) &&
                facts.refs.context[i] == RefContext::call) {
                continue; // only a per-reference result identifies a call to this name
            }
            const auto scope = scopes.find(facts.refs.enclosing[i]);
            if (!import && scope == scopes.end()) {
                continue;
            }
            const Source& source = import ? any : scope->second;
            const auto& range = facts.refs.range[i];
            sites.push_back({file, range.bytes.begin, range.bytes.end, source.certain, source.node,
                             range.start_line, import});
            sites.back().shared = source.shared;
        }
    }
    std::ranges::sort(sites, {}, [](const ReferenceSite& site) {
        return std::tuple{site.file, site.begin, site.as.empty(), !site.certain};
    });
    sites.erase(std::unique(sites.begin(), sites.end(),
                            [](const ReferenceSite& a, const ReferenceSite& b) {
                                return a.file == b.file && a.begin == b.begin;
                            }),
                sites.end());
    return sites;
}

} // namespace ulsp::indexer
