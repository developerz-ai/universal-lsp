#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP

#include "lookup.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace ulsp::analysis::resolve {

namespace lookup_detail {
inline bool member_kind(extract::DefKind kind) {
    return kind == extract::DefKind::method || kind == extract::DefKind::field;
}

inline bool class_like(extract::DefKind kind) {
    return kind == extract::DefKind::class_ || kind == extract::DefKind::interface ||
           kind == extract::DefKind::type || kind == extract::DefKind::module;
}
} // namespace lookup_detail

/// Resolve a visible namespace alias (`namespace fs = lib;`) to its target.
/// Only a single alias of that name visible at `where` is accepted: an
/// ambiguous or invisible alias yields an empty result, never a guess.
/// Alias chains are followed, with a cycle treated as ambiguity.
using CppAliasIndex = std::map<std::string_view, std::vector<std::uint32_t>, std::less<>>;

inline std::uint32_t cpp_scope_at(const extract::FileFacts& facts, extract::Span at) {
    auto best = extract::kNone;
    for (std::uint32_t i = 0; i < facts.defs.size(); ++i) {
        const auto range = facts.defs.range[i].bytes;
        if (facts.defs.kind[i] == extract::DefKind::module && range.begin <= at.begin &&
            at.begin < range.end &&
            (best == extract::kNone || range.begin > facts.defs.range[best].bytes.begin)) {
            best = i;
        }
    }
    return best;
}

inline CppAliasIndex cpp_alias_index(const extract::FileFacts& facts) {
    CppAliasIndex index;
    for (std::uint32_t i = 0; i < facts.namespace_aliases.size(); ++i) {
        index[facts.str(facts.namespace_aliases.name[i])].push_back(i);
    }
    return index;
}

inline std::string cpp_namespace_alias(const CppAliasIndex& index, const extract::FileFacts& facts,
                                       std::string_view name, extract::Span at,
                                       extract::Span* target_at = nullptr) {
    std::string current(name);
    for (std::size_t hop = 0; hop < 16; ++hop) {
        std::string_view next;
        std::size_t matches = 0;
        extract::Span declaration{};
        const auto split = current.rfind("::");
        const auto bucket =
            index.find(split == std::string::npos ? std::string_view(current)
                                                  : std::string_view(current).substr(split + 2));
        if (bucket == index.end()) {
            return hop == 0 ? std::string{} : current;
        }
        for (const auto i : bucket->second) {
            const auto& stmt = facts.namespace_aliases.statement[i];
            const auto& scope = facts.namespace_aliases.scope[i];
            if (at.begin < stmt.end) {
                continue;
            }
            if (split != std::string::npos) {
                const auto owner = cpp_scope_at(facts, stmt);
                if (owner == extract::kNone ||
                    facts.str(facts.defs.qualified_name[owner]) != current.substr(0, split)) {
                    continue;
                }
            } else if (at.begin < scope.begin || at.end > scope.end) {
                continue;
            }
            next = facts.str(facts.namespace_aliases.target[i]);
            declaration = stmt;
            ++matches;
        }
        if (matches == 0) {
            return hop == 0 ? std::string{} : current;
        }
        if (matches != 1 || next.empty()) {
            return {};
        }
        if (next == current) {
            return {};
        }
        current = std::string(next);
        at = {declaration.begin, declaration.begin};
        if (target_at) {
            *target_at = at;
        }
    }
    return {};
}

/// Resolve an alias for lookup: returns `name` unchanged when no visible
/// alias applies, so callers can use the result without an extra branch.
inline std::string cpp_namespace_resolve(const CppAliasIndex& index,
                                         const extract::FileFacts& facts, std::string_view name,
                                         extract::Span at) {
    auto resolved = cpp_namespace_alias(index, facts, name, at);
    return resolved.empty() ? std::string(name) : resolved;
}

inline std::uint32_t cpp_alias_enclosing(const extract::FileFacts& facts, std::uint32_t enclosing,
                                         extract::Span declaration) {
    (void)enclosing;
    return cpp_scope_at(facts, declaration);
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
