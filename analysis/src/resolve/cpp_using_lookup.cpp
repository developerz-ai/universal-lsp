#include "cpp_namespace_lookup.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <ranges>
#include <vector>

namespace ulsp::analysis::resolve {

Outcome Lookup::qualified(std::string_view receiver, std::string_view name,
                          extract::RefContext context, std::uint32_t enclosing, bool alias_bound) {
    const auto& defs = facts_.defs;
    auto scope = enclosing;
    // A local alias target was already bound in its declaration's scope.
    const auto expanded = self_.language == "cpp" && reference_offset_ && !alias_bound
                              ? cpp_namespace_alias(receiver, *reference_offset_)
                              : std::string(receiver);
    if (expanded.empty()) {
        return {};
    }
    if (expanded != receiver) {
        scope = extract::kNone;
    }
    const auto class_like = [](extract::DefKind kind) {
        return kind == extract::DefKind::class_ || kind == extract::DefKind::interface ||
               kind == extract::DefKind::type || kind == extract::DefKind::module;
    };
    while (scope != extract::kNone && !class_like(defs.kind[scope])) {
        scope = defs.parent[scope];
    }
    for (;;) {
        std::string q(scope == extract::kNone ? std::string_view{}
                                              : facts_.str(defs.qualified_name[scope]));
        if (!q.empty()) {
            q += self_.sep;
        }
        q += expanded;
        q += self_.sep;
        q += name;
        std::vector<SymRef> found;
        if (const auto qsid = ws_.strings.find(q)) {
            for (const auto& e : ws_.names.by_qname(*qsid)) {
                ++ws_.candidates_examined;
                if (e.family == self_.family && e.global && reachable(e) &&
                    accepts(context, e.kind)) {
                    found.push_back(e.ref);
                }
            }
        }
        if (self_.language == "cpp") {
            std::vector<FileId> visible_files{file_};
            for (std::size_t i = 0; i < visible_files.size(); ++i) {
                const auto id = visible_files[i];
                const auto& record = rec(id);
                for (std::size_t j = 0; j < record.imports.size(); ++j) {
                    if (id == file_ && reference_offset_ &&
                        record.surface().imports.range[j].bytes.end > *reference_offset_) {
                        continue;
                    }
                    for (const auto target : record.imports[j].targets) {
                        if (std::ranges::find(visible_files, target) == visible_files.end()) {
                            visible_files.push_back(target);
                        }
                    }
                }
            }
            const auto included = [&](FileId id) {
                return std::ranges::find(visible_files, id) != visible_files.end();
            };
            std::erase_if(found, [&](SymRef ref) {
                return ref.file == file_ && reference_offset_ &&
                       facts_.defs.name_range[ref.def].bytes.end > *reference_offset_;
            });
            const auto target_scope = std::string_view(q).substr(0, q.size() - name.size() - 2);
            for (const auto& e : ws_.names.by_name(consult(name))) {
                if (e.family != self_.family || !e.global || !reachable(e) ||
                    !included(e.ref.file) || !accepts(context, e.kind) ||
                    (e.ref.file == file_ && reference_offset_ &&
                     facts_.defs.name_range[e.ref.def].bytes.end > *reference_offset_)) {
                    continue;
                }
                const auto& source = rec(e.ref.file).surface();
                auto parent = source.defs.parent[e.ref.def];
                bool inline_seen = false;
                while (parent != extract::kNone) {
                    const auto qualified = source.str(source.defs.qualified_name[parent]);
                    if (qualified == target_scope) {
                        break;
                    }
                    bool is_inline = false;
                    if (const auto sid = ws_.strings.find(qualified)) {
                        consult(source.str(source.defs.name[parent]));
                        for (const auto& module : ws_.names.by_qname(*sid)) {
                            if (module.family == self_.family && module.global &&
                                reachable(module) && included(module.ref.file) &&
                                module.kind == extract::DefKind::module &&
                                (module.ref.file != file_ || !reference_offset_ ||
                                 facts_.defs.name_range[module.ref.def].bytes.end <=
                                     *reference_offset_) &&
                                rec(module.ref.file).surface().static_parameters(module.ref.def) ==
                                    "inline namespace") {
                                is_inline = true;
                                break;
                            }
                        }
                    }
                    if (!is_inline) {
                        break;
                    }
                    inline_seen = true;
                    parent = source.defs.parent[parent];
                }
                if (inline_seen && parent != extract::kNone &&
                    source.str(source.defs.qualified_name[parent]) == target_scope) {
                    found.push_back(e.ref);
                }
            }
            // Direct and inline members are both visible before workspace fallback.
            const auto workspace =
                std::ranges::partition(found, [&](SymRef ref) { return included(ref.file); });
            if (workspace.begin() != found.begin()) {
                const auto visible = std::ranges::subrange(found.begin(), workspace.begin());
                const auto removed = std::ranges::remove_if(workspace, [&](SymRef ref) {
                    const auto& candidate = rec(ref.file);
                    return std::ranges::none_of(visible, [&](SymRef decl) {
                        const auto& source = rec(decl.file).surface();
                        return decl.file != file_ &&
                               source.str(source.defs.qualified_name[decl.def]) == q &&
                               std::ranges::any_of(candidate.imports, [&](const auto& import) {
                                   return std::ranges::find(import.targets, decl.file) !=
                                          import.targets.end();
                               });
                    });
                });
                found.erase(removed.begin(), removed.end());
            }
        }
        if (self_.language != "cpp" &&
            std::ranges::any_of(found, [this](SymRef ref) { return ref.file == file_; })) {
            std::erase_if(found, [this](SymRef ref) { return ref.file != file_; });
        }
        if (auto o = Outcome::of(std::move(found), graph::Provenance::resolved);
            o.kind != Outcome::Kind::none) {
            return o;
        }
        if (scope == extract::kNone) {
            return {};
        }
        do {
            scope = defs.parent[scope];
        } while (scope != extract::kNone && !class_like(defs.kind[scope]));
    }
}

bool Lookup::cpp_member_using(SymRef owner, std::string_view name,
                              const std::vector<SymRef>& found) const {
    const auto& facts = rec(owner.file).surface();
    const auto span = facts.defs.range[owner.def].bytes;
    for (std::size_t i = 0; i < facts.imports.size(); ++i) {
        const auto spec = facts.str(facts.imports.spec[i]);
        const auto statement = facts.imports.range[i].bytes;
        if (statement.begin < span.begin || statement.end > span.end ||
            !spec.ends_with(std::string("::") + std::string(name))) {
            continue;
        }
        bool nested = false;
        for (std::size_t d = 0; d < facts.defs.size(); ++d) {
            const auto inner = facts.defs.range[d].bytes;
            if (d != owner.def && inner.begin > span.begin && inner.end <= span.end &&
                inner.begin <= statement.begin && inner.end >= statement.end) {
                nested = true;
                break;
            }
        }
        if (nested) {
            continue;
        }
        if (std::ranges::all_of(found, [&](SymRef target) {
                const auto& target_facts = rec(target.file).surface();
                const auto qualified =
                    target_facts.str(target_facts.defs.qualified_name[target.def]);
                return qualified == spec ||
                       (qualified.size() > spec.size() && qualified.ends_with(spec) &&
                        qualified.substr(qualified.size() - spec.size() - 2, 2) == "::");
            })) {
            return true;
        }
    }
    return false;
}

bool Lookup::cpp_namespace_function(SymRef ref) const {
    const auto& record = rec(ref.file);
    const auto& facts = record.surface();
    const auto parent = facts.defs.parent[ref.def];
    if (record.language != "cpp" || facts.defs.kind[ref.def] != extract::DefKind::method ||
        (parent != extract::kNone && facts.defs.kind[parent] != extract::DefKind::module)) {
        return false;
    }
    const auto qualified = facts.str(facts.defs.qualified_name[ref.def]);
    const auto separator = qualified.rfind("::");
    if (separator == std::string_view::npos) {
        return false;
    }
    const auto owner = ws_.strings.find(qualified.substr(0, separator));
    if (!owner) {
        return false;
    }
    std::vector<FileId> closure{ref.file};
    for (std::size_t i = 0; i < closure.size(); ++i) {
        const auto id = closure[i];
        const auto& source = rec(id);
        for (std::size_t j = 0; j < source.imports.size(); ++j) {
            if (id == ref.file && source.surface().imports.range[j].bytes.end >
                                      facts.defs.range[ref.def].bytes.begin) {
                continue;
            }
            for (const auto target : source.imports[j].targets) {
                if (std::ranges::find(closure, target) == closure.end()) {
                    closure.push_back(target);
                }
            }
        }
    }
    for (const auto& candidate : ws_.names.by_qname(*owner)) {
        if (candidate.family != record.family || candidate.kind != extract::DefKind::module) {
            continue;
        }
        if (std::ranges::find(closure, candidate.ref.file) != closure.end() &&
            (candidate.ref.file != ref.file || facts.defs.range[candidate.ref.def].bytes.begin <
                                                   facts.defs.range[ref.def].bytes.begin)) {
            return true;
        }
    }
    return false;
}

std::string Lookup::cpp_namespace_alias(std::string_view name, std::uint32_t at,
                                        unsigned depth) const {
    if (depth >= 64) {
        return {};
    }
    std::string value(name);
    std::vector<std::string> seen;
    while (std::ranges::find(seen, value) == seen.end()) {
        seen.push_back(value);
        bool changed = false;
        const auto split = value.find("::");
        const auto prefix = value.substr(0, split);
        const auto suffix = split == std::string::npos ? std::string{} : value.substr(split);
        std::string best;
        std::uint32_t best_scope = 0;
        bool local = false;
        bool ambiguous = false;
        std::vector<FileId> visible{file_};
        std::vector<std::uint32_t> visible_at{at};
        for (std::size_t k = 0; k < visible.size(); ++k) {
            const auto id = visible[k];
            const auto& record = rec(id);
            const auto& facts = record.surface();
            const auto& imports = facts.imports;
            for (std::size_t i = 0; i < imports.size(); ++i) {
                if (id == file_ && imports.range[i].bytes.end > at) {
                    continue;
                }
                for (const auto target : record.imports[i].targets) {
                    if (std::ranges::find(visible, target) == visible.end()) {
                        visible.push_back(target);
                        visible_at.push_back(id == file_ ? imports.range[i].bytes.begin
                                                         : visible_at[k]);
                    }
                }
            }
            const auto& aliases = facts.namespace_aliases;
            for (std::size_t i = 0; i < aliases.size(); ++i) {
                const auto statement = aliases.statement[i];
                const auto scope = aliases.scope[i];
                if (facts.str(aliases.name[i]) != prefix || (id == file_ && statement.end > at)) {
                    continue;
                }
                bool nested = false;
                for (const auto span : facts.defs.range) {
                    if (id != file_ && span.bytes.begin <= statement.begin &&
                        span.bytes.end >= statement.end) {
                        nested = true;
                        break;
                    }
                }
                if (!nested && (id != file_ || (scope.begin <= at && scope.end > at))) {
                    if (!changed || (id != file_ && !local) ||
                        (id == file_ && (!local || scope.begin >= best_scope))) {
                        const auto spec = facts.str(aliases.target[i]);
                        std::string target;
                        std::string owner;
                        std::uint32_t owner_begin = 0;
                        for (std::size_t d = 0; d < facts.defs.size(); ++d) {
                            const auto span = facts.defs.range[d].bytes;
                            if (facts.defs.kind[d] == extract::DefKind::module &&
                                span.begin <= statement.begin && span.end >= statement.end &&
                                span.begin >= owner_begin) {
                                owner = std::string(facts.str(facts.defs.qualified_name[d]));
                                owner_begin = span.begin;
                            }
                        }
                        const bool rooted = spec.starts_with("::");
                        std::string spelling(rooted ? spec.substr(2) : spec);
                        if (rooted) {
                            owner.clear();
                        } else {
                            Lookup declaration(ws_, id, facts, consulted_, stems_);
                            const auto expanded = declaration.cpp_namespace_alias(
                                spelling, statement.begin, depth + 1);
                            if (expanded != spelling) {
                                spelling = expanded;
                                owner.clear();
                            }
                        }
                        while (!spelling.empty()) {
                            auto candidate = owner;
                            if (!candidate.empty()) {
                                candidate += "::";
                            }
                            candidate += spelling;
                            if (cpp_namespace_visible(ws_, id, candidate, statement.begin) ||
                                (id != file_ &&
                                 (cpp_namespace_visible(ws_, file_, candidate, visible_at[k]) ||
                                  cpp_namespace_visible_at_include(ws_, file_, at, id,
                                                                   statement.begin, candidate)))) {
                                target = candidate;
                                break;
                            }
                            const auto cut = owner.rfind("::");
                            if (owner.empty()) {
                                break;
                            }
                            owner = cut == std::string::npos ? "" : owner.substr(0, cut);
                        }
                        if (changed && (id != file_ || (local && scope.begin == best_scope)) &&
                            best != target + suffix) {
                            ambiguous = true;
                        } else if (!changed ||
                                   (id == file_ && (!local || scope.begin > best_scope))) {
                            ambiguous = false;
                        }
                        best = target.empty() ? std::string{} : target + suffix;
                        best_scope = scope.begin;
                        local = id == file_;
                        changed = true;
                    }
                }
            }
        }
        if (!changed) {
            return value;
        }
        if (ambiguous || best.empty()) {
            return {};
        }
        return best;
    }
    return {};
}

Outcome Lookup::cpp_using(Sid name, std::string_view text, extract::RefContext context) {
    if (self_.language != "cpp" || !reference_offset_) {
        return {};
    }

    struct Event {
        std::uint32_t offset;
        std::uint32_t row;
        bool definition;
    };

    std::vector<SymRef> declared;
    std::vector<SymRef> bound;
    std::vector<FileId> active;
    std::uint32_t best_scope = 0;
    bool have_scope = false;
    auto walk = [&](auto&& visit, FileId id, std::uint32_t limit) -> void {
        if (std::ranges::find(active, id) != active.end()) {
            return;
        }
        active.push_back(id);
        const auto& record = rec(id);
        const auto& facts = record.surface();
        std::vector<Event> events;
        for (const auto d : record.by_name.find(name)) {
            if (facts.defs.name_range[d].bytes.end <= limit) {
                events.push_back({facts.defs.name_range[d].bytes.end, d, true});
            }
        }
        for (std::uint32_t i = 0; i < record.imports.size(); ++i) {
            if (facts.imports.range[i].bytes.end <= limit) {
                events.push_back({facts.imports.range[i].bytes.end, i, false});
            }
        }
        std::ranges::stable_sort(events, {}, &Event::offset);
        for (const auto event : events) {
            if (event.definition) {
                declared.push_back({id, event.row});
                continue;
            }
            const auto j = event.row;
            for (const auto target : record.imports[j].targets) {
                visit(visit, target, UINT32_MAX);
            }
            const auto spec = facts.str(facts.imports.spec[j]);
            const auto pos = spec.rfind("::");
            const bool using_enum = spec.starts_with("enum ");
            if (!using_enum && (pos == std::string_view::npos || spec.substr(pos + 2) != text)) {
                continue;
            }
            const auto scope = facts.imports.scope[j];
            if (id == file_ &&
                (scope.begin > *reference_offset_ || scope.end <= *reference_offset_)) {
                continue;
            }
            bool nested = false;
            for (const auto span : facts.defs.range) {
                if (id != file_ && span.bytes.begin <= facts.imports.range[j].bytes.begin &&
                    span.bytes.end >= facts.imports.range[j].bytes.end) {
                    nested = true;
                    break;
                }
            }
            if (nested) {
                continue;
            }
            const auto rank = id == file_ ? scope.begin + 1 : 0;
            if (have_scope && rank < best_scope) {
                continue;
            }
            if (!have_scope || rank > best_scope) {
                bound.clear();
                best_scope = rank;
                have_scope = true;
            }
            std::string enum_name =
                using_enum ? std::string(spec.substr(5)) + "::" + std::string(text) : "";
            if (using_enum && !enum_name.starts_with("::")) {
                std::uint32_t owner = extract::kNone;
                for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
                    const auto span = facts.defs.range[d].bytes;
                    if (facts.defs.kind[d] == extract::DefKind::module &&
                        span.begin <= facts.imports.range[j].bytes.begin &&
                        span.end >= facts.imports.range[j].bytes.end &&
                        (owner == extract::kNone ||
                         span.begin >= facts.defs.range[owner].bytes.begin)) {
                        owner = d;
                    }
                }
                if (owner != extract::kNone) {
                    const auto qualified =
                        std::string(facts.str(facts.defs.qualified_name[owner])) + "::" + enum_name;
                    if (std::ranges::any_of(declared, [&](SymRef target) {
                            const auto& target_facts = rec(target.file).surface();
                            return target_facts.str(target_facts.defs.qualified_name[target.def]) ==
                                   qualified;
                        })) {
                        enum_name = qualified;
                    }
                }
            } else if (using_enum) {
                enum_name.erase(0, 2);
            }
            for (const auto target : declared) {
                const auto& target_facts = rec(target.file).surface();
                if (target_facts.str(target_facts.defs.qualified_name[target.def]) ==
                        (using_enum ? std::string_view(enum_name) : spec) &&
                    accepts(context, target_facts.defs.kind[target.def])) {
                    bound.push_back(target);
                }
            }
        }
        active.pop_back();
    };
    walk(walk, file_, *reference_offset_);
    return bound.empty() ? Outcome{} : Outcome::of(std::move(bound), graph::Provenance::resolved);
}

} // namespace ulsp::analysis::resolve
