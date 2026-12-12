#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP

#include "lookup.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace ulsp::analysis::resolve {

/// Resolve a visible namespace alias (`namespace fs = lib;`) to its target.
/// Only a single alias of that name visible at `where` is accepted: an
/// ambiguous or invisible alias yields an empty result, never a guess.
/// Alias chains are followed, with a cycle treated as ambiguity.
inline std::string cpp_namespace_alias(const extract::FileFacts& facts, std::string_view name,
                                       extract::Span at) {
    std::string current(name);
    for (std::size_t hop = 0; hop < 16; ++hop) {
        std::string_view next;
        std::size_t matches = 0;
        for (std::size_t i = 0; i < facts.namespace_aliases.size(); ++i) {
            if (facts.str(facts.namespace_aliases.name[i]) != current) {
                continue;
            }
            const auto& stmt = facts.namespace_aliases.statement[i];
            const auto& scope = facts.namespace_aliases.scope[i];
            if (at.begin < stmt.end || at.begin < scope.begin || at.end > scope.end) {
                continue;
            }
            next = facts.str(facts.namespace_aliases.target[i]);
            ++matches;
        }
        if (matches != 1 || next.empty()) {
            return {};
        }
        if (next == current) {
            return {};
        }
        current = std::string(next);
        bool chains = false;
        for (std::size_t i = 0; i < facts.namespace_aliases.size(); ++i) {
            if (facts.str(facts.namespace_aliases.name[i]) == current) {
                chains = true;
                break;
            }
        }
        if (!chains) {
            return current;
        }
    }
    return {};
}

/// Resolve an alias for lookup: returns `name` unchanged when no visible
/// alias applies, so callers can use the result without an extra branch.
inline std::string cpp_namespace_resolve(const extract::FileFacts& facts, std::string_view name,
                                         extract::Span at) {
    auto resolved = cpp_namespace_alias(facts, name, at);
    return resolved.empty() ? std::string(name) : resolved;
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
            if (defs.kind[module] != extract::DefKind::module || qualified != wanted) {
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

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP
