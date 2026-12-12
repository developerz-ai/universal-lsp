#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP

#include "lookup.hpp"

#include <algorithm>
#include <vector>

namespace ulsp::analysis::resolve {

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
    std::vector<FileId> visited;
    const auto statement = facts.namespace_directives.statement.front().end;
    const auto scope = facts.namespace_directives.scope.front();
    const auto at = facts.refs.range[ref].bytes;
    if (at.begin < statement || at.begin < scope.begin || at.end > scope.end) {
        return {};
    }
    const auto reference = at.begin;
    const auto wanted = ws.strings.str(name_space);
    const auto type_name = ws.strings.str(name);
    const auto visit = [&](const auto& self, FileId current) -> void {
        if (std::ranges::find(visited, current) != visited.end()) {
            return;
        }
        visited.push_back(current);
        const FileRecord& here = ws.records[current];
        if (!here.live) {
            return;
        }
        const extract::FileFacts& source = here.surface();
        const auto& defs = source.defs;
        for (std::uint32_t module = 0; module < defs.size(); ++module) {
            const auto qualified = source.str(defs.qualified_name[module]);
            if (defs.kind[module] != extract::DefKind::module ||
                defs.name_range[module].bytes.end > statement || qualified != wanted) {
                continue;
            }
            for (std::uint32_t def = 0; def < defs.size(); ++def) {
                if (defs.kind[def] != extract::DefKind::class_ || defs.parent[def] != module ||
                    source.str(defs.name[def]) != type_name ||
                    defs.name_range[def].bytes.end > reference) {
                    continue;
                }
                classes.push_back({current, def});
            }
        }
        for (const auto& imp : here.imports) {
            if (!imp.wildcard) {
                continue;
            }
            for (const FileId target : imp.targets) {
                self(self, target);
            }
        }
    };
    visit(visit, id);
    if (classes.size() != 1) {
        return {};
    }
    const auto& found = classes.front();
    return Outcome::of({{found.file, found.def}}, graph::Provenance::resolved);
}

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP
