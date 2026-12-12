#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP

#include "lookup.hpp"

#include <algorithm>
#include <vector>

namespace ulsp::analysis::resolve {

inline Outcome cpp_namespace_lookup(const FileRecord& file, const extract::FileFacts& facts,
                                    FileId id, Sid name, Sid name_space, std::uint32_t ref) {
    const auto& defs = facts.defs;
    const auto entries = file.by_name.find(name);
    const auto namespaces = file.by_name.find(name_space);
    // The extractor certified the source surface. Any competing same-file
    // spelling, even in another scope, prevents promotion in this subset.
    if (entries.size() != 1 || namespaces.size() != 1) {
        return {};
    }
    const auto target = entries.front();
    const auto owner = namespaces.front();
    if (defs.kind[target] != extract::DefKind::class_ || defs.parent[target] != owner ||
        defs.kind[owner] != extract::DefKind::module || defs.parent[owner] != extract::kNone ||
        facts.str(defs.qualified_name[owner]) !=
            facts.str(facts.namespace_directives.name.front()) ||
        defs.name_range[owner].bytes.end > facts.namespace_directives.statement.front().begin ||
        defs.name_range[target].bytes.end > facts.refs.range[ref].bytes.begin) {
        return {};
    }
    return Outcome::of({{id, target}}, graph::Provenance::resolved);
}

/// Resolve a bare type name covered by `using namespace name_space;` in `tu`
/// from the files `tu` includes, transitively. The unit's own definitions are
/// excluded: the extractor-certified same-file lookup owns those, and a case it
/// rejects (too late, another scope, a shadowing alias) must stay rejected.
/// A file outside the closure contributes nothing, however it spells the
/// namespace: an unincluded declaration does not exist for this unit.
inline Outcome cpp_namespace_lookup_in_closure(Workspace& ws, FileId tu, Sid name,
                                               std::string_view name_space, std::uint32_t before) {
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
            if (defs.kind[target] != extract::DefKind::class_ || span.begin == span.end) {
                continue;
            }
            // The directive names a namespace: the type must sit in it.
            const auto owner = defs.parent[target];
            if (owner == extract::kNone || defs.kind[owner] != extract::DefKind::module ||
                defs.parent[owner] != extract::kNone ||
                facts.str(defs.qualified_name[owner]) != name_space) {
                continue;
            }
            found.push_back({id, target});
        }
    }
    return Outcome::of(std::move(found), graph::Provenance::resolved);
}

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP
