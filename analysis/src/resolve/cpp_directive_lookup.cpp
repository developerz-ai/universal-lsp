#include "cpp_namespace_lookup.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <vector>

namespace ulsp::analysis::resolve {

Outcome Lookup::cpp_included_directives(Sid name, extract::RefContext context) {
    if (self_.language != "cpp" || !reference_offset_ ||
        (context != extract::RefContext::call && context != extract::RefContext::type)) {
        return {};
    }
    std::vector<FileId> closure{file_};
    for (std::size_t i = 0; i < closure.size(); ++i) {
        const auto id = closure[i];
        const auto& record = rec(id);
        for (std::size_t j = 0; j < record.imports.size(); ++j) {
            if (id == file_ && record.surface().imports.range[j].bytes.end > *reference_offset_) {
                continue;
            }
            for (const auto target : record.imports[j].targets) {
                if (std::ranges::find(closure, target) == closure.end()) {
                    closure.push_back(target);
                }
            }
        }
    }
    std::vector<SymRef> found;
    for (const auto id : closure) {
        const auto& facts = rec(id).surface();
        const auto& directives = facts.namespace_directives;
        for (std::size_t d = 0; d < directives.size(); ++d) {
            const auto scope = directives.scope[d];
            if (id == file_ &&
                (directives.statement[d].end > *reference_offset_ ||
                 scope.begin > *reference_offset_ || scope.end <= *reference_offset_)) {
                continue;
            }
            if (id == file_) {
                bool in_class = false;
                for (std::size_t def = 0; def < facts.defs.size(); ++def) {
                    const auto span = facts.defs.range[def].bytes;
                    if (facts.defs.kind[def] == extract::DefKind::class_ &&
                        span.begin <= scope.begin && span.end >= scope.end &&
                        std::ranges::none_of(facts.defs.range, [&](auto inner) {
                            return inner.bytes.begin > span.begin &&
                                   inner.bytes.begin <= scope.begin && inner.bytes.end >= scope.end;
                        })) {
                        in_class = true;
                        break;
                    }
                }
                if (in_class) {
                    continue;
                }
            }
            if (id != file_) {
                bool nested = false;
                for (const auto span : facts.defs.range) {
                    if (span.bytes.begin <= directives.statement[d].begin &&
                        span.bytes.end >= directives.statement[d].end) {
                        nested = true;
                        break;
                    }
                }
                if (nested) {
                    continue;
                }
            }
            std::string namespace_name(facts.str(directives.name[d]));
            std::vector<std::string> seen;
            while (std::ranges::find(seen, namespace_name) == seen.end()) {
                seen.push_back(namespace_name);
                bool changed = false;
                const auto split = namespace_name.find("::");
                const auto prefix = namespace_name.substr(0, split);
                consult(prefix);
                const auto suffix =
                    split == std::string::npos ? std::string{} : namespace_name.substr(split);
                const auto& aliases = facts.namespace_aliases;
                const auto at = directives.statement[d].begin;
                for (std::size_t i = 0; i < aliases.size(); ++i) {
                    if (aliases.statement[i].end > at || aliases.scope[i].begin > at ||
                        aliases.scope[i].end <= at || facts.str(aliases.name[i]) != prefix) {
                        continue;
                    }
                    namespace_name = std::string(facts.str(aliases.target[i])) + suffix;
                    changed = true;
                    break;
                }
                if (!changed && id != file_) {
                    for (const auto ancestor : closure) {
                        const auto& parent = rec(ancestor);
                        const auto& parent_facts = parent.surface();
                        for (std::size_t include = 0; include < parent.imports.size(); ++include) {
                            if (ancestor == file_ && parent_facts.imports.range[include].bytes.end >
                                                         *reference_offset_) {
                                continue;
                            }
                            std::vector<FileId> descendants = parent.imports[include].targets;
                            for (std::size_t k = 0; k < descendants.size(); ++k) {
                                for (const auto& imp : rec(descendants[k]).imports) {
                                    for (const auto target : imp.targets) {
                                        if (std::ranges::find(descendants, target) ==
                                            descendants.end()) {
                                            descendants.push_back(target);
                                        }
                                    }
                                }
                            }
                            if (std::ranges::find(descendants, id) == descendants.end()) {
                                continue;
                            }
                            for (std::size_t earlier = 0; earlier < parent.imports.size();
                                 ++earlier) {
                                if (parent_facts.imports.range[earlier].bytes.end >
                                    parent_facts.imports.range[include].bytes.begin) {
                                    continue;
                                }
                                std::vector<FileId> siblings = parent.imports[earlier].targets;
                                for (std::size_t k = 0; k < siblings.size(); ++k) {
                                    const auto& sibling = rec(siblings[k]);
                                    const auto& sf = sibling.surface();
                                    const auto& sibling_aliases = sf.namespace_aliases;
                                    for (std::size_t a = 0; a < sibling_aliases.size(); ++a) {
                                        const auto statement = sibling_aliases.statement[a];
                                        if (sf.str(sibling_aliases.name[a]) != prefix ||
                                            std::ranges::any_of(sf.defs.range, [&](auto span) {
                                                return span.bytes.begin <= statement.begin &&
                                                       span.bytes.end >= statement.end;
                                            })) {
                                            continue;
                                        }
                                        namespace_name =
                                            std::string(sf.str(sibling_aliases.target[a])) + suffix;
                                        changed = true;
                                        break;
                                    }
                                    if (changed) {
                                        break;
                                    }
                                    for (const auto& import : sibling.imports) {
                                        for (const auto target : import.targets) {
                                            if (std::ranges::find(siblings, target) ==
                                                siblings.end()) {
                                                siblings.push_back(target);
                                            }
                                        }
                                    }
                                }
                                if (changed)
                                    break;
                            }
                            if (changed)
                                break;
                        }
                        if (changed)
                            break;
                    }
                }
                if (!changed) {
                    break;
                }
            }
            if (id == file_ &&
                !cpp_namespace_visible(ws_, file_, namespace_name, directives.statement[d].begin)) {
                continue;
            }
            auto result = cpp_namespace_lookup_in_closure(
                ws_, file_, name, namespace_name, *reference_offset_, context,
                id != file_ || context == extract::RefContext::call);
            found.insert(found.end(), result.targets.begin(), result.targets.end());
        }
    }
    return Outcome::of(std::move(found), graph::Provenance::resolved);
}

} // namespace ulsp::analysis::resolve
