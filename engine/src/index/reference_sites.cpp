#include "engine/index/reference_sites.hpp"

#include "analysis/extract/code_words.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/whole_sets.hpp"
#include "index/file_refs.hpp"
#include "index/single_refs.hpp"

#include <algorithm>
#include <iterator>
#include <map>
#include <ranges>
#include <set>
#include <tuple>

namespace ulsp::indexer {

using analysis::extract::kNone;
using analysis::extract::name_byte;
using analysis::extract::RefContext;
using analysis::graph::EdgeKind;

analysis::extract::Span identifier_in(std::string_view text, analysis::extract::Span span,
                                      std::string_view name) {
    if (span.end > text.size() || span.begin > span.end || name.empty()) {
        return span;
    }
    const auto within = text.substr(span.begin, span.end - span.begin);
    // `perform` is not what `perform_later` spells.
    const auto part = [&](std::size_t at) {
        const auto end = at + name.size();
        return (at != 0 && name_byte(within[at - 1]) && name_byte(name.front())) ||
               (end != within.size() && name_byte(within[end]) && name_byte(name.back()));
    };
    auto at = within.rfind(name);
    while (at != std::string_view::npos && part(at)) {
        at = at == 0 ? std::string_view::npos : within.rfind(name, at - 1);
    }
    if (at == std::string_view::npos) {
        return span;
    }
    const auto begin = span.begin + static_cast<std::uint32_t>(at);
    return {begin, begin + static_cast<std::uint32_t>(name.size())};
}

bool hands_on(const analysis::extract::FileFacts& facts, std::uint32_t ref) {
    const auto def = facts.refs.enclosing[ref];
    return def != kNone && facts.defs.kind[def] == analysis::extract::DefKind::method &&
           facts.defs.name_range[def].bytes.begin == facts.refs.range[ref].bytes.begin;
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

/// The node that owns the references in definition `def` of `file`: kNone, the file's.
static std::uint32_t source_of(const IndexSnapshot& snap, std::uint32_t file, std::uint32_t def) {
    return def == kNone ? snap.file_node(file) : snap.row_node(snap.rows_of_file(file)[def]);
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
        // By the labels, not by who has an edge to it: `Till(limit=3)` has one to the class, or to
        // one below that has this constructor.
        const auto callee = snap.graph().id(snap.row_node(owner_row));
        for (std::uint32_t file = 0; file < snap.files().size(); ++file) {
            const auto& there = snap.files()[file];
            if (there->is_config()) {
                continue;
            }
            for (const auto& t : there->resolved.keyword_targets) {
                if (t.callee_node != callee || t.parameter != parameter.parameter) {
                    continue;
                }
                const auto& refs = there->extracted->facts().refs;
                const auto& range = refs.range[t.reference];
                out.push_back({file, range.bytes.begin, range.bytes.end, true,
                               source_of(snap, file, refs.enclosing[t.reference]), range.start_line,
                               false, true, false});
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
    const auto written = facts.written(i);
    return written == name ||
           (facts.refs.context[i] == RefContext::write && facts.refs.receiver[i].length != 0 &&
            name.size() == written.size() + 1 && name.ends_with('=') && name.starts_with(written));
}

void sites_in_sources(const IndexSnapshot& snap, std::span<const std::uint32_t> sources,
                      std::string_view name, bool certain, std::vector<ReferenceSite>& out) {
    std::map<std::uint32_t, std::map<std::uint32_t, std::uint32_t>> files; // of each its scopes
    for (const auto source : sources) {
        const NodeRef& ref = snap.graph().ref(source);
        files[ref.file].emplace(ref.row == kNoIndex ? kNone : snap.row_def(ref.row), source);
    }
    for (const auto& [file, scopes] : files) {
        const auto& record = snap.files()[file];
        if (record->is_config()) {
            continue;
        }
        const auto& facts = record->extracted->facts();
        for (std::uint32_t i = 0; i < facts.refs.size(); ++i) {
            // A keyword label names a parameter, never a symbol of its own name.
            if (!spells(facts, i, name) || facts.refs.keyword_owner(i) != nullptr) {
                continue;
            }
            const bool import = facts.refs.context[i] == RefContext::import;
            const auto scope = scopes.find(facts.refs.enclosing[i]);
            if (!import && scope == scopes.end()) {
                continue;
            }
            const auto& source = scope == scopes.end() ? *scopes.begin() : *scope;
            const auto& range = facts.refs.range[i];
            out.push_back({file, range.bytes.begin, range.bytes.end, certain, source.second,
                           range.start_line, import});
        }
    }
}

/// `look(ref)` for the references of `file` that may spell `name`, those in `scopes` and the
/// imports among them, in the order of the text. What else there is of them it is for `look` to
/// leave out: without `read` that is the whole file.
template <class Look>
static void each_ref(FileRefs* read, std::uint32_t file, const analysis::extract::FileFacts& facts,
                     std::span<const std::uint32_t> scopes, std::string_view name,
                     const Look& look) {
    if (read != nullptr) {
        std::ranges::for_each(read->of_name(file, scopes, name), look);
        return;
    }
    for (std::uint32_t i = 0; i < facts.refs.size(); ++i) {
        look(i);
    }
}

EdgeProof proof_of(const QueryEdge& edge) noexcept {
    return certain(edge) ? EdgeProof::proven : EdgeProof::guess;
}

bool only_reads(const analysis::extract::FileFacts& facts, std::uint32_t ref) {
    const auto context = facts.refs.context[ref];
    const auto kind = analysis::graph::edge_kind(context);
    return context != RefContext::write && !(kind && analysis::graph::is_call(*kind));
}

std::vector<ReferenceSite> sites_between(const IndexSnapshot& snap, std::uint32_t user,
                                         std::span<const std::uint32_t> used, std::string_view name,
                                         EdgeProof edge, std::span<const std::uint32_t> together,
                                         FileRefs* read) {
    std::vector<ReferenceSite> out;
    const NodeRef& from = snap.graph().ref(user);
    const auto& record = snap.files()[from.file];
    if (record->is_config()) {
        return out;
    }
    const auto scope = from.row == kNoIndex ? kNone : snap.row_def(from.row);
    const auto its = [&](std::uint32_t node) {
        return std::ranges::find(used, node) != used.end();
    };
    const SingleRefs single(snap, used.front(), its);
    const SingleRefs of_all(snap, used.front(), [&](std::uint32_t node) {
        return its(node) || std::ranges::find(together, node) != together.end();
    });
    const auto& facts = record->extracted->facts();
    each_ref(read, from.file, facts, std::span(&scope, 1), name, [&](std::uint32_t i) {
        const bool import = facts.refs.context[i] == RefContext::import;
        if ((!import && facts.refs.enclosing[i] != scope) || !spells(facts, i, name) ||
            facts.refs.keyword_owner(i) != nullptr) {
            return;
        }
        const auto means = import ? RefMeaning::open : single.of(from.file, i);
        if (means == RefMeaning::another) {
            return;
        }
        const bool certain =
            means == RefMeaning::subject ||
            (means == RefMeaning::of_edge && edge == EdgeProof::proven) ||
            (means == RefMeaning::one_of && of_all.of(from.file, i) == RefMeaning::subject);
        const auto& range = facts.refs.range[i];
        out.push_back({from.file, range.bytes.begin, range.bytes.end, certain, user,
                       range.start_line, import});
        out.back().reads = only_reads(facts, i);
    });
    return out;
}

std::vector<ReferenceSite> reference_sites(const IndexSnapshot& snap, std::uint32_t node,
                                           std::span<const std::uint32_t> together,
                                           FileRefs* read) {
    const NodeRef& subject = snap.graph().ref(node);
    if (subject.row == kNoIndex) {
        return {}; // a file is imported, not referenced by name
    }
    const auto& table = snap.symbols();
    const std::string_view name = table.name(subject.row);
    const auto entity = snap.graph().entity(node);
    const auto ours = [&](std::uint32_t target) {
        return std::ranges::find(entity, target) != entity.end() ||
               std::ranges::find(together, target) != together.end();
    };
    auto edges = snap.graph().entity_in(node);
    settle_together(snap, together, edges);

    struct Source {
        std::uint32_t node = 0;
        bool certain = false; // some use of its scope is proven
    };

    // By file, then scope: a file is read once, however many of its functions use it.
    std::map<std::uint32_t, std::map<std::uint32_t, Source>> files;
    for (const QueryEdge& e : edges) {
        if (!is_dependency(e.kind)) {
            continue;
        }
        const NodeRef& from = snap.graph().ref(e.node);
        Source& source = files[from.file][from.row == kNoIndex ? kNone : snap.row_def(from.row)];
        source = {e.node, source.certain || certain(e)};
    }
    const SingleRefs single(snap, node, ours);
    std::vector<ReferenceSite> sites;
    for (const auto& [file, scopes] : files) {
        if (snap.files()[file]->is_config()) {
            continue;
        }
        const auto& facts = snap.files()[file]->extracted->facts();
        const auto add = [&, there = file](std::uint32_t i, const Source& source, bool proven) {
            const auto& range = facts.refs.range[i];
            const bool certain = source.certain && proven;
            sites.push_back({there, range.bytes.begin, range.bytes.end, certain, source.node,
                             range.start_line, facts.refs.context[i] == RefContext::import});
            sites.back().shared = source.certain && !proven;
        };
        std::vector<std::uint32_t> imports;
        bool another = false; // one of them uses another of the name as well
        std::vector<std::uint32_t> around;
        std::ranges::copy(std::views::keys(scopes), std::back_inserter(around));
        each_ref(read, file, facts, around, name, [&, &its = scopes, there = file](auto i) {
            // A keyword label names a parameter, never a symbol of its own name.
            if (!spells(facts, i, name) || facts.refs.keyword_owner(i) != nullptr) {
                return;
            }
            if (facts.refs.context[i] == RefContext::import) {
                imports.push_back(i);
                return;
            }
            const auto scope = its.find(facts.refs.enclosing[i]);
            if (scope == its.end()) {
                return;
            }
            const auto means = single.of(there, i);
            if (means == RefMeaning::another) {
                another = true;
            } else {
                add(i, scope->second, means == RefMeaning::of_edge || means == RefMeaning::subject);
            }
        });
        // An import's name is brought in for every scope: as unsure as the least sure.
        const Source& any = std::ranges::min_element(scopes, {}, [](const auto& s) {
                                return s.second.certain;
                            })->second;
        for (const auto i : imports) {
            add(i, any, !another);
        }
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
