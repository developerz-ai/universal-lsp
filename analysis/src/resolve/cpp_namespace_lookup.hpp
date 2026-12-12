#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP

#include "lookup.hpp"

#include <algorithm>
#include <string>
#include <unordered_set>
#include <vector>

namespace ulsp::analysis::resolve {

inline bool cpp_namespace_visible(Workspace& ws, FileId tu, std::string_view name,
                                  std::uint32_t before) {
    std::vector<FileId> closure{tu};
    for (std::size_t i = 0; i < closure.size(); ++i) {
        const auto id = closure[i];
        const auto& record = ws.records[id];
        if (!record.live) {
            continue;
        }
        const auto& facts = record.surface();
        for (std::size_t d = 0; d < facts.defs.size(); ++d) {
            if (facts.defs.kind[d] == extract::DefKind::module &&
                facts.str(facts.defs.qualified_name[d]) == name &&
                (id != tu || facts.defs.name_range[d].bytes.end <= before)) {
                return true;
            }
        }
        for (std::size_t j = 0; j < record.imports.size(); ++j) {
            if (id == tu && facts.imports.range[j].bytes.end > before) {
                continue;
            }
            for (const auto target : record.imports[j].targets) {
                if (std::ranges::find(closure, target) == closure.end()) {
                    closure.push_back(target);
                }
            }
        }
    }
    return false;
}

/// The class a single `using namespace N;` brings into an unqualified
/// signature type. Look through the ref file's include closure, prove exactly
/// one class of N is declared there before the ref, and only then resolve.
inline Outcome cpp_namespace_lookup(Workspace& ws, const extract::FileFacts& facts, FileId id,
                                    Sid name, Sid name_space, std::uint32_t ref) {
    if (facts.namespace_directives.size() != 1) {
        return {};
    }

    struct Candidate {
        FileId file;
        std::uint32_t def;
    };

    std::vector<Candidate> classes;
    std::unordered_set<FileId> visited;
    std::unordered_set<FileId> visited_at_directive;
    std::vector<std::pair<FileId, bool>> pending{{id, true}};
    bool namespace_visible = false;
    constexpr std::size_t kWorkBudget = 1024;
    std::size_t work = 0;
    const auto statement = facts.namespace_directives.statement.front().end;
    const auto scope = facts.namespace_directives.scope.front();
    const auto at = facts.refs.range[ref].bytes;
    if (at.begin < statement || at.begin < scope.begin || at.end > scope.end) {
        return {};
    }
    const auto reference = at.begin;
    const auto wanted = ws.strings.str(name_space);
    const auto type_name = ws.strings.str(name);
    while (!pending.empty()) {
        if (++work > kWorkBudget) {
            return {};
        }
        const auto [current, before_directive] = pending.back();
        pending.pop_back();
        const bool first = visited.insert(current).second;
        const bool first_at_directive =
            before_directive && visited_at_directive.insert(current).second;
        if (!first && !first_at_directive) {
            continue;
        }
        const FileRecord& here = ws.records[current];
        if (!here.live) {
            return {};
        }
        const extract::FileFacts& source = here.surface();
        const auto& defs = source.defs;
        for (std::uint32_t module = 0; module < defs.size(); ++module) {
            if (++work > kWorkBudget) {
                return {};
            }
            const auto qualified = source.str(defs.qualified_name[module]);
            if (defs.kind[module] != extract::DefKind::module || qualified != wanted ||
                defs.parent[module] != extract::kNone) {
                continue;
            }
            if (before_directive &&
                (current != id || defs.name_range[module].bytes.end <= statement)) {
                namespace_visible = true;
            }
            if (!first) {
                continue;
            }
            for (std::uint32_t def = 0; def < defs.size(); ++def) {
                if (++work > kWorkBudget) {
                    return {};
                }
                if (defs.kind[def] != extract::DefKind::class_ || defs.parent[def] != module ||
                    source.str(defs.name[def]) != type_name ||
                    (current == id && defs.name_range[def].bytes.end > reference)) {
                    continue;
                }
                classes.push_back({current, def});
            }
        }
        for (std::size_t i = 0; i < here.imports.size(); ++i) {
            const auto& imp = here.imports[i];
            if (!imp.wildcard) {
                continue;
            }
            if (current == id && source.imports.range[i].bytes.end > reference) {
                continue;
            }
            for (const FileId target : imp.targets) {
                if (++work > kWorkBudget) {
                    return {};
                }
                pending.emplace_back(
                    target, before_directive &&
                                (current != id || source.imports.range[i].bytes.end <= statement));
            }
        }
    }
    if (!namespace_visible || classes.size() != 1) {
        return {};
    }
    const auto& found = classes.front();
    return Outcome::of({{found.file, found.def}}, graph::Provenance::resolved);
}

/// Resolve a bare type name covered by `using namespace name_space;` in `tu`
/// from the files `tu` includes, transitively. The unit's own definitions are
/// excluded: the extractor-certified same-file lookup owns those, and a case it
/// rejects (too late, another scope, a shadowing alias) must stay rejected.
/// A file outside the closure contributes nothing, however it spells the
/// namespace: an unincluded declaration does not exist for this unit.
inline Outcome
cpp_namespace_lookup_in_closure(Workspace& ws, FileId tu, Sid name, std::string_view name_space,
                                std::uint32_t before,
                                extract::RefContext context = extract::RefContext::type) {
    std::vector<SymRef> found;
    std::vector<FileId> closure{tu};
    for (std::size_t i = 0; i < closure.size(); ++i) {
        const auto id = closure[i];
        const auto& record = ws.records[id];
        const auto& imports = record.surface().imports;
        for (std::size_t j = 0; j < record.imports.size(); ++j) {
            if (id == tu && imports.range[j].bytes.end > before) {
                continue;
            }
            for (const auto target : record.imports[j].targets) {
                if (std::ranges::find(closure, target) == closure.end()) {
                    closure.push_back(target);
                }
            }
        }
    }
    std::vector<std::string> namespaces{std::string(name_space)};
    for (std::size_t n = 0; n < namespaces.size(); ++n) {
        for (const auto id : closure) {
            if (!ws.files.live(id)) {
                continue;
            }
            const auto& facts = ws.records[id].surface();
            const auto& defs = facts.defs;
            const auto& directives = facts.namespace_directives;
            for (std::size_t d = 0; d < directives.size(); ++d) {
                const auto statement = directives.statement[d];
                if (id == tu && statement.end > before) {
                    continue;
                }
                std::uint32_t owner = extract::kNone;
                for (std::uint32_t k = 0; k < defs.size(); ++k) {
                    const auto span = defs.range[k].bytes;
                    if (defs.kind[k] == extract::DefKind::module && span.begin <= statement.begin &&
                        span.end >= statement.end &&
                        (owner == extract::kNone || span.begin >= defs.range[owner].bytes.begin)) {
                        owner = k;
                    }
                }
                if (owner == extract::kNone ||
                    facts.str(defs.qualified_name[owner]) != namespaces[n] ||
                    directives.scope[d].begin < defs.range[owner].bytes.begin ||
                    directives.scope[d].end > defs.range[owner].bytes.end) {
                    continue;
                }
                const std::string target(facts.str(directives.name[d]));
                if (std::ranges::find(namespaces, target) == namespaces.end()) {
                    namespaces.push_back(target);
                }
            }
        }
    }
    for (const auto id : closure) {
        // The unit's own definitions are the certified lookup's case; a case it
        // rejects (declared after the directive, another scope, a shadowing
        // alias) must stay rejected, never be re-derived from here.
        if (id == tu || !ws.files.live(id)) {
            continue;
        }
        const auto& record = ws.records[id];
        const auto& facts = record.surface();
        const auto& defs = facts.defs;
        for (const auto target : record.by_name.find(name)) {
            const auto span = defs.range[target].bytes;
            if (!accepts(context, defs.kind[target]) || span.begin == span.end) {
                continue;
            }
            // The directive names a namespace: the type must sit in it.
            const auto owner = defs.parent[target];
            if (owner == extract::kNone || defs.kind[owner] != extract::DefKind::module ||
                std::ranges::find(namespaces, facts.str(defs.qualified_name[owner])) ==
                    namespaces.end()) {
                continue;
            }
            found.push_back({id, target});
        }
    }
    return Outcome::of(std::move(found), graph::Provenance::resolved);
}

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP
