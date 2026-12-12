#include "cpp_namespace_lookup.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <vector>

namespace ulsp::analysis::resolve {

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
    if (record.language != "cpp" || facts.defs.kind[ref.def] != extract::DefKind::method ||
        facts.defs.parent[ref.def] != extract::kNone) {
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

std::string Lookup::cpp_namespace_alias(std::string_view name, std::uint32_t at) const {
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
        std::vector<FileId> visible{file_};
        for (std::size_t k = 0; k < visible.size(); ++k) {
            const auto id = visible[k];
            const auto& record = rec(id);
            const auto& facts = record.surface();
            const auto& imports = facts.imports;
            for (std::size_t i = 0; i < imports.size(); ++i) {
                if (id == file_ && imports.range[i].bytes.end > at) {
                    continue;
                }
                if (imports.bound_count[i] == 1 &&
                    facts.str(imports.bound_names[imports.first_bound[i]]) == prefix &&
                    (id != file_ || (imports.scope[i].begin <= at && imports.scope[i].end > at))) {
                    if (!changed ||
                        (id == file_ && (!local || imports.scope[i].begin >= best_scope))) {
                        best = std::string(facts.str(imports.spec[i])) + suffix;
                        best_scope = imports.scope[i].begin;
                        local = id == file_;
                        changed = true;
                    }
                }
                for (const auto target : record.imports[i].targets) {
                    if (std::ranges::find(visible, target) == visible.end()) {
                        visible.push_back(target);
                    }
                }
            }
        }
        if (!changed) {
            return value;
        }
        value = std::move(best);
    }
    return {};
}

Outcome Lookup::cpp_using(Sid name, std::string_view text, extract::RefContext context) {
    if (self_.language == "cpp" && reference_offset_) {
        std::vector<FileId> visible{file_};
        for (std::size_t i = 0; i < visible.size(); ++i) {
            const auto id = visible[i];
            const auto& record = rec(id);
            const auto& facts = record.surface();
            for (std::size_t j = 0; j < record.imports.size(); ++j) {
                if (id == file_ && facts.imports.range[j].bytes.end > *reference_offset_) {
                    continue;
                }
                for (const auto target : record.imports[j].targets) {
                    if (std::ranges::find(visible, target) == visible.end()) {
                        visible.push_back(target);
                    }
                }
            }
        }
        std::vector<SymRef> bound;
        std::uint32_t best_scope = 0;
        bool have_scope = false;
        for (const auto id : visible) {
            const auto& record = rec(id);
            const auto& facts = record.surface();
            for (std::size_t j = 0; j < facts.imports.size(); ++j) {
                const auto spec = facts.str(facts.imports.spec[j]);
                const auto pos = spec.rfind("::");
                const bool using_enum = spec.starts_with("enum ");
                if ((!using_enum &&
                     (pos == std::string_view::npos || spec.substr(pos + 2) != text)) ||
                    (id == file_ && facts.imports.range[j].bytes.end > *reference_offset_)) {
                    continue;
                }
                const auto scope = facts.imports.scope[j];
                if (id == file_ &&
                    (scope.begin > *reference_offset_ || scope.end <= *reference_offset_)) {
                    continue;
                }
                // Only global using-declarations are visible across an include.
                bool nested = false;
                for (std::uint32_t d = 0; id != file_ && d < facts.defs.size(); ++d) {
                    const auto span = facts.defs.range[d].bytes;
                    if (span.begin <= facts.imports.range[j].bytes.begin &&
                        span.end >= facts.imports.range[j].bytes.end) {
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
                std::vector<FileId> prior{id};
                for (std::size_t k = 0; k < prior.size(); ++k) {
                    const auto source = prior[k];
                    const auto& r = rec(source);
                    for (std::size_t x = 0; x < r.imports.size(); ++x) {
                        if (source == id && r.surface().imports.range[x].bytes.end >
                                                facts.imports.range[j].bytes.begin) {
                            continue;
                        }
                        for (const auto target : r.imports[x].targets) {
                            std::vector<FileId> descendants{target};
                            for (std::size_t n = 0; n < descendants.size(); ++n) {
                                for (const auto& imp : rec(descendants[n]).imports) {
                                    for (const auto child : imp.targets) {
                                        if (std::ranges::find(descendants, child) ==
                                            descendants.end()) {
                                            descendants.push_back(child);
                                        }
                                    }
                                }
                            }
                            if (std::ranges::find(descendants, id) != descendants.end()) {
                                continue;
                            }
                            if (std::ranges::find(prior, target) == prior.end()) {
                                prior.push_back(target);
                            }
                        }
                    }
                }
                for (const auto source : prior) {
                    const auto& r = rec(source);
                    const auto& defs = r.surface().defs;
                    for (const auto d : r.by_name.find(name)) {
                        const auto qualified = r.surface().str(defs.qualified_name[d]);
                        const std::string enum_name =
                            using_enum ? std::string(spec.substr(5)) + "::" + std::string(text)
                                       : "";
                        if (qualified == (using_enum ? std::string_view(enum_name) : spec) &&
                            accepts(context, defs.kind[d]) &&
                            (source != id ||
                             defs.name_range[d].bytes.end <= facts.imports.range[j].bytes.begin)) {
                            bound.push_back({source, d});
                        }
                    }
                }
                if (id != file_) {
                    for (const auto ancestor : visible) {
                        if (ancestor == id || ancestor == file_) {
                            continue;
                        }
                        const auto& parent = rec(ancestor);
                        const auto& parent_facts = parent.surface();
                        for (std::size_t include = 0; include < parent.imports.size(); ++include) {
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
                                    for (const auto& imp : rec(siblings[k]).imports) {
                                        for (const auto target : imp.targets) {
                                            if (std::ranges::find(siblings, target) ==
                                                siblings.end()) {
                                                siblings.push_back(target);
                                            }
                                        }
                                    }
                                }
                                for (const auto sibling : siblings) {
                                    const auto& sibling_record = rec(sibling);
                                    const auto& sibling_facts = sibling_record.surface();
                                    for (const auto d : sibling_record.by_name.find(name)) {
                                        const auto qualified =
                                            sibling_facts.str(sibling_facts.defs.qualified_name[d]);
                                        const std::string enum_name =
                                            using_enum ? std::string(spec.substr(5)) +
                                                             "::" + std::string(text)
                                                       : "";
                                        if (qualified ==
                                                (using_enum ? std::string_view(enum_name) : spec) &&
                                            accepts(context, sibling_facts.defs.kind[d])) {
                                            bound.push_back({sibling, d});
                                        }
                                    }
                                }
                            }
                            for (const auto d : parent.by_name.find(name)) {
                                const auto qualified =
                                    parent_facts.str(parent_facts.defs.qualified_name[d]);
                                const std::string enum_name =
                                    using_enum
                                        ? std::string(spec.substr(5)) + "::" + std::string(text)
                                        : "";
                                if (qualified ==
                                        (using_enum ? std::string_view(enum_name) : spec) &&
                                    accepts(context, parent_facts.defs.kind[d]) &&
                                    parent_facts.defs.name_range[d].bytes.end <=
                                        parent_facts.imports.range[include].bytes.begin) {
                                    bound.push_back({ancestor, d});
                                }
                            }
                        }
                    }
                    for (std::size_t include = 0; include < self_.imports.size(); ++include) {
                        if (facts_.imports.range[include].bytes.end > *reference_offset_) {
                            continue;
                        }
                        std::vector<FileId> included = self_.imports[include].targets;
                        for (std::size_t k = 0; k < included.size(); ++k) {
                            const auto& parent = rec(included[k]);
                            for (const auto& imp : parent.imports) {
                                for (const auto target : imp.targets) {
                                    if (std::ranges::find(included, target) == included.end()) {
                                        included.push_back(target);
                                    }
                                }
                            }
                        }
                        if (std::ranges::find(included, id) == included.end()) {
                            continue;
                        }
                        for (std::size_t earlier = 0; earlier < self_.imports.size(); ++earlier) {
                            if (facts_.imports.range[earlier].bytes.end >
                                facts_.imports.range[include].bytes.begin) {
                                continue;
                            }
                            std::vector<FileId> siblings = self_.imports[earlier].targets;
                            for (std::size_t k = 0; k < siblings.size(); ++k) {
                                for (const auto& imp : rec(siblings[k]).imports) {
                                    for (const auto target : imp.targets) {
                                        if (std::ranges::find(siblings, target) == siblings.end()) {
                                            siblings.push_back(target);
                                        }
                                    }
                                }
                            }
                            for (const auto sibling : siblings) {
                                const auto& sibling_record = rec(sibling);
                                const auto& sibling_facts = sibling_record.surface();
                                for (const auto d : sibling_record.by_name.find(name)) {
                                    const auto qualified =
                                        sibling_facts.str(sibling_facts.defs.qualified_name[d]);
                                    const std::string enum_name =
                                        using_enum
                                            ? std::string(spec.substr(5)) + "::" + std::string(text)
                                            : "";
                                    if (qualified ==
                                            (using_enum ? std::string_view(enum_name) : spec) &&
                                        accepts(context, sibling_facts.defs.kind[d])) {
                                        bound.push_back({sibling, d});
                                    }
                                }
                            }
                        }
                        for (const auto d : self_.by_name.find(name)) {
                            const auto qualified = facts_.str(facts_.defs.qualified_name[d]);
                            const std::string enum_name =
                                using_enum ? std::string(spec.substr(5)) + "::" + std::string(text)
                                           : "";
                            if (qualified == (using_enum ? std::string_view(enum_name) : spec) &&
                                accepts(context, facts_.defs.kind[d]) &&
                                facts_.defs.name_range[d].bytes.end <=
                                    facts_.imports.range[include].bytes.begin) {
                                bound.push_back({file_, d});
                            }
                        }
                    }
                }
            }
        }
        if (!bound.empty()) {
            return Outcome::of(std::move(bound), graph::Provenance::resolved);
        }
    }
    return {};
}

} // namespace ulsp::analysis::resolve
