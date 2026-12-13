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
                const auto suffix =
                    split == std::string::npos ? std::string{} : namespace_name.substr(split);
                for (std::size_t i = 0; i < facts.imports.size(); ++i) {
                    const auto& imports = facts.imports;
                    if (imports.range[i].bytes.end > directives.statement[d].begin ||
                        imports.scope[i].begin > directives.statement[d].begin ||
                        imports.scope[i].end <= directives.statement[d].begin ||
                        imports.bound_count[i] != 1 ||
                        facts.str(imports.bound_names[imports.first_bound[i]]) != prefix) {
                        continue;
                    }
                    namespace_name = std::string(facts.str(imports.spec[i])) + suffix;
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
                                    for (std::size_t a = 0; a < sf.imports.size(); ++a) {
                                        bool nested = false;
                                        for (const auto span : sf.defs.range) {
                                            if (span.bytes.begin <=
                                                    sf.imports.range[a].bytes.begin &&
                                                span.bytes.end >= sf.imports.range[a].bytes.end) {
                                                nested = true;
                                                break;
                                            }
                                        }
                                        if (!nested && sf.imports.bound_count[a] == 1 &&
                                            sf.str(sf.imports
                                                       .bound_names[sf.imports.first_bound[a]]) ==
                                                prefix) {
                                            namespace_name =
                                                std::string(sf.str(sf.imports.spec[a])) + suffix;
                                            changed = true;
                                            break;
                                        }
                                        for (const auto target : sibling.imports[a].targets) {
                                            if (std::ranges::find(siblings, target) ==
                                                siblings.end()) {
                                                siblings.push_back(target);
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
            auto result = cpp_namespace_lookup_in_closure(ws_, file_, name, namespace_name,
                                                          *reference_offset_, context, id != file_);
            found.insert(found.end(), result.targets.begin(), result.targets.end());
        }
    }
    return Outcome::of(std::move(found), graph::Provenance::resolved);
}

} // namespace ulsp::analysis::resolve
