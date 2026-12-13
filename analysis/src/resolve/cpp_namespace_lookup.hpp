#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP

#include "lookup.hpp"

#include <algorithm>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

// Walk the translation unit in include order and stop at the alias declaration.
// A namespace in an earlier sibling is visible there, but one in a later
// sibling is not. Active files, rather than globally visited files, prevent
// cycles without discarding a subsequent inclusion at a different position.
inline bool cpp_namespace_visible_at_include(Workspace& ws, FileId tu, std::uint32_t before,
                                             FileId declaration, std::uint32_t at,
                                             std::string_view name) {
    struct Event {
        std::uint32_t offset;
        std::uint32_t row;
        bool definition;
        bool stop;
    };

    std::vector<FileId> active;
    bool visible = false;
    bool reached = false;
    std::size_t work = 0;
    auto walk = [&](auto&& visit, FileId id, std::uint32_t limit) -> void {
        if (reached || ++work > 4096 || std::ranges::find(active, id) != active.end()) {
            return;
        }
        active.push_back(id);
        const auto& record = ws.records[id];
        const auto& facts = record.surface();
        std::vector<Event> events;
        for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
            if (facts.defs.kind[d] == extract::DefKind::module &&
                facts.str(facts.defs.qualified_name[d]) == name &&
                facts.defs.name_range[d].bytes.end <= limit) {
                events.push_back({facts.defs.name_range[d].bytes.end, d, true, false});
            }
        }
        for (std::uint32_t i = 0; i < record.imports.size(); ++i) {
            if (facts.imports.range[i].bytes.end <= limit) {
                events.push_back({facts.imports.range[i].bytes.end, i, false, false});
            }
        }
        if (id == declaration && at <= limit) {
            events.push_back({at, 0, false, true});
        }
        std::ranges::stable_sort(events, {}, &Event::offset);
        for (const auto event : events) {
            if (event.stop) {
                reached = true;
                break;
            }
            if (event.definition) {
                visible = true;
            } else {
                for (const auto target : record.imports[event.row].targets) {
                    visit(visit, target, UINT32_MAX);
                    if (reached) {
                        break;
                    }
                }
            }
            if (reached) {
                break;
            }
        }
        active.pop_back();
    };
    walk(walk, tu, before);
    return reached && visible;
}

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
inline std::uint32_t cpp_scope_at(const CppAliasIndex& index, extract::Span at) {
    const auto it = std::upper_bound(index.scopes.begin(), index.scopes.end(), at.begin,
                                     [](auto pos, const auto& entry) { return pos < entry.first; });
    return it == index.scopes.begin() ? extract::kNone : std::prev(it)->second;
}

inline CppAliasIndex cpp_alias_index(const extract::FileFacts& facts) {
    CppAliasIndex index;
    if (facts.namespace_aliases.size() == 0) {
        return index;
    }

    struct Event {
        std::uint32_t pos;
        std::uint32_t def;
        bool start;
    };

    std::vector<Event> events;
    for (std::uint32_t i = 0; i < facts.defs.size(); ++i) {
        const auto range = facts.defs.range[i].bytes;
        if (facts.defs.kind[i] == extract::DefKind::module && range.begin < range.end) {
            events.push_back({range.begin, i, true});
            events.push_back({range.end, i, false});
            const std::string name(facts.str(facts.defs.qualified_name[i]));
            auto [it, inserted] = index.namespaces.emplace(name, range.begin);
            if (!inserted) {
                it->second = std::min(it->second, range.begin);
            }
        }
    }
    std::ranges::sort(events, {}, &Event::pos);
    std::set<std::pair<std::uint32_t, std::uint32_t>> active;
    for (std::size_t i = 0; i < events.size();) {
        const auto pos = events[i].pos;
        do {
            const auto& event = events[i++];
            const auto key = std::pair{facts.defs.range[event.def].bytes.begin, event.def};
            if (event.start) {
                active.insert(key);
            } else {
                active.erase(key);
            }
        } while (i < events.size() && events[i].pos == pos);
        index.scopes.emplace_back(pos, active.empty() ? extract::kNone : active.rbegin()->second);
    }
    for (std::uint32_t i = 0; i < facts.namespace_aliases.size(); ++i) {
        const auto owner = cpp_scope_at(index, facts.namespace_aliases.statement[i]);
        index.owners.push_back(owner);
        const auto owner_name = owner == extract::kNone
                                    ? std::string_view{}
                                    : facts.str(facts.defs.qualified_name[owner]);
        index
            .aliases[{std::string(owner_name),
                      std::string(facts.str(facts.namespace_aliases.name[i]))}]
            .push_back(i);
    }
    return index;
}

inline std::string cpp_namespace_alias(const CppAliasIndex& index, const extract::FileFacts& facts,
                                       std::string_view name, extract::Span at,
                                       extract::Span* target_at = nullptr, std::size_t depth = 0) {
    if (index.aliases.empty() || depth >= 16) {
        return {};
    }
    std::string current(name);
    bool expanded = false;
    for (std::size_t hop = 0; hop < 16; ++hop) {
        const auto first_separator = current.find("::");
        if (first_separator != std::string::npos && first_separator != 0) {
            extract::Span qualifier_at{};
            auto qualifier = cpp_namespace_alias(index, facts, current.substr(0, first_separator),
                                                 at, &qualifier_at, depth + 1);
            if (!qualifier.empty()) {
                qualifier.append(current, first_separator, std::string::npos);
                current = std::move(qualifier);
                expanded = true;
                at = qualifier_at;
                if (target_at) {
                    *target_at = at;
                }
            }
        }
        std::string_view next;
        std::size_t matches = 0;
        extract::Span declaration{};
        const auto split = current.rfind("::");
        const auto owner_def = cpp_scope_at(index, at);
        std::string owner = owner_def == extract::kNone
                                ? std::string{}
                                : std::string(facts.str(facts.defs.qualified_name[owner_def]));
        const auto qualifier =
            split == std::string::npos ? std::string{} : current.substr(0, split);
        const auto short_name = split == std::string::npos ? current : current.substr(split + 2);
        if (current.starts_with("::")) {
            owner.clear();
        }
        for (;;) {
            std::string wanted = owner;
            if (!qualifier.empty()) {
                if (!wanted.empty()) {
                    wanted += "::";
                }
                wanted += qualifier.starts_with("::") ? qualifier.substr(2) : qualifier;
            }
            const auto bucket = index.aliases.find({wanted, short_name});
            if (bucket != index.aliases.end()) {
                for (const auto i : bucket->second) {
                    const auto& stmt = facts.namespace_aliases.statement[i];
                    const auto& scope = facts.namespace_aliases.scope[i];
                    if (at.begin < stmt.end) {
                        continue;
                    }
                    if (index.owners[i] == extract::kNone && split == std::string::npos &&
                        (at.begin < scope.begin || at.end > scope.end)) {
                        continue;
                    }
                    next = facts.str(facts.namespace_aliases.target[i]);
                    declaration = stmt;
                    ++matches;
                }
            }
            if (matches != 0 || owner.empty()) {
                break;
            }
            if (!qualifier.empty()) {
                const auto first = qualifier.substr(0, qualifier.find("::"));
                auto enclosing_name = owner;
                enclosing_name += "::";
                enclosing_name += first;
                const auto existing = index.namespaces.find(enclosing_name);
                if (existing != index.namespaces.end() && existing->second < at.begin) {
                    break;
                }
            }
            const auto parent = owner.rfind("::");
            owner = parent == std::string::npos ? std::string{} : owner.substr(0, parent);
        }
        if (matches == 0) {
            return hop == 0 && !expanded ? std::string{} : current;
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

inline std::uint32_t cpp_alias_enclosing(const CppAliasIndex& index, std::uint32_t enclosing,
                                         extract::Span declaration) {
    (void)enclosing;
    return cpp_scope_at(index, declaration);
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
        // A header whose preprocessor surface is not transparent can change a
        // class signature for this translation unit. Without a full preprocessing
        // pass we cannot certify the type it appears to declare: leave the
        // reference unresolved. Unparsed facts carry the same uncertainty.
        if (source.cpp_preproc_sensitive || source.unparsed) {
            return {};
        }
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
/// from the files `tu` includes, transitively. Caller definitions are included
/// only when the directive originates in an included file.
/// A file outside the closure contributes nothing, however it spells the
/// namespace: an unincluded declaration does not exist for this unit.
inline Outcome cpp_namespace_lookup_in_closure(
    Workspace& ws, FileId tu, Sid name, std::string_view name_space, std::uint32_t before,
    extract::RefContext context = extract::RefContext::type, bool include_caller = false) {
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
        // Same-file directives use the certified lookup instead.
        if ((id == tu && !include_caller) || !ws.files.live(id)) {
            continue;
        }
        const auto& record = ws.records[id];
        const auto& facts = record.surface();
        const auto& defs = facts.defs;
        for (const auto target : record.by_name.find(name)) {
            const auto span = defs.range[target].bytes;
            if (!accepts(context, defs.kind[target]) || span.begin == span.end ||
                (id == tu && defs.name_range[target].bytes.end > before)) {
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

/// A translation-unit-scope `using namespace X;` makes the names of X visible
/// to the refs that follow it. An include carries X's definitions into the
/// translation unit, but the include's export table holds only top-level defs,
/// so a namespaced class is not findable through it. Promote only when the
/// directive precedes the ref and exactly one class of X exists across the
/// included headers. Anything less (no class, a competing spelling) stays
/// conservative.
///
/// `files` is the referencing file's wildcard-import closure. `facts` and
/// `record` describe the referencing file, `id` is its FileId.
Outcome cpp_included_namespace_lookup(const Workspace& ws, const FileRecord& record,
                                      const extract::FileFacts& facts, FileId id, Sid name,
                                      std::uint32_t ref, std::span<const FileId> files);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CPP_NAMESPACE_LOOKUP_HPP
