// `K::Fire` with `using K = Kind;`: what is inside an alias is inside the type it stands for,
// looked up where the alias is written.
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "lookup.hpp"

namespace ulsp::analysis::resolve {

using extract::RefContext;

std::optional<CppLookup::Spelled> CppLookup::spelled(SymRef alias, const From& at) const {
    constexpr int max_hops = 16;
    const auto row = lookup_.cpp_alias(alias);
    if (!row || at.depth >= max_hops) {
        return std::nullopt;
    }
    const auto& facts = rec(alias.file).surface();
    const auto& defs = facts.defs;
    const auto type = facts.str(facts.cpp->hidden.type[row->row]).substr(1);
    const auto offset = facts.cpp->hidden.at[row->row];
    if (type.empty() || !unit_->tu.last(alias.file, offset, at.point)) {
        return std::nullopt;
    }
    auto owner = defs.parent[alias.def];
    while (owner != extract::kNone && !extract::owns_members(defs.kind[owner])) {
        owner = defs.parent[owner];
    }
    return Spelled{.type = type,
                   .at = {.file = alias.file,
                          .offset = offset,
                          .point = unit_->tu.last_in(alias.file, offset, at.point),
                          .owner = owner == extract::kNone
                                       ? std::string{}
                                       : cpp_untemplated(facts.str(defs.qualified_name[owner])),
                          .depth = at.depth + 1}};
}

std::optional<SymRef> CppLookup::unaliased(SymRef type, std::string_view name, const From& at,
                                           bool& uncertain) {
    for (auto place = at; lookup_.cpp_alias(type);) {
        const auto of = spelled(type, place);
        if (!of) {
            return std::nullopt;
        }
        // `using X = T;` in a template of `T` is no `T` of the namespace around it.
        Lookup there(ws_, of->at.file, rec(of->at.file).surface(), lookup_.consulted_,
                     lookup_.stems_);
        there.at_ = of->at.offset;
        if (there.cpp_hidden_head(cpp_join(of->type, name))) {
            return std::nullopt;
        }
        const auto scopes = resolve_path(of->type, of->at);
        if (scopes.found.size() != 1 || scopes.found.front().type.empty() ||
            scopes.found.front().type.front() == type) {
            return std::nullopt;
        }
        type = scopes.found.front().type.front();
        const auto& facts = rec(type.file).surface();
        uncertain = uncertain || scopes.uncertain || scopes.conditional ||
                    in_conditional(of->at.file, of->at.offset, at) ||
                    lookup_.cpp_specialized(facts.str(facts.defs.qualified_name[type.def]));
        place = of->at;
    }
    return type;
}

CppFound CppLookup::in_type(SymRef type, std::string_view name, RefContext context,
                            const From& at) {
    bool uncertain = false;
    const auto held = unaliased(type, name, at, uncertain);
    if (!held) {
        return {};
    }
    auto out = class_level(*held, name, context, at);
    out.uncertain = out.uncertain || uncertain;
    return out;
}

} // namespace ulsp::analysis::resolve
