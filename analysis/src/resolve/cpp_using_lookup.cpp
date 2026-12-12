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
                bool nested = false;
                for (const auto span : facts.defs.range) {
                    if (id != file_ && span.bytes.begin <= imports.range[i].bytes.begin &&
                        span.bytes.end >= imports.range[i].bytes.end) {
                        nested = true;
                        break;
                    }
                }
                if (imports.bound_count[i] == 1 &&
                    facts.str(imports.bound_names[imports.first_bound[i]]) == prefix && !nested &&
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
            const std::string enum_name =
                using_enum ? std::string(spec.substr(5)) + "::" + std::string(text) : "";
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
