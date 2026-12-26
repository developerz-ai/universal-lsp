#include "inherited_types.hpp"

#include "records.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using extract::RefContext;
using graph::Provenance;

bool inherits_types(std::string_view language) {
    return language == "java" || language == "csharp" || language == "kotlin" ||
           language == "swift" || language == "scala";
}

Outcome guess(std::vector<SymRef> types) {
    auto o = Outcome::of(std::move(types), Provenance::heuristic);
    o.demote();
    return o;
}

Outcome not_looked_through() {
    Outcome o;
    o.kind = Outcome::Kind::over_cap;
    return o;
}

} // namespace

bool InheritedTypes::too_many(Sid name) const {
    return in_.ws_.names.by_name(name).size() > std::size_t{4} * kCandidateCap;
}

void InheritedTypes::drop_unseen(std::vector<SymRef>& types, std::uint32_t scope) const {
    const auto is_interface = [](const extract::FileFacts& facts, std::uint32_t def) {
        return def != extract::kNone && facts.defs.kind[def] == extract::DefKind::interface;
    };
    std::erase_if(types, [&](SymRef type) {
        const auto& there = in_.rec(type.file).surface();
        const auto shown = there.defs.visibility[type.def];
        const bool of_interface = is_interface(there, there.defs.parent[type.def]);
        const bool unsaid = shown == extract::Visibility::unspecified;
        const std::string_view language = in_.self_.language;
        if (language == "kotlin" && of_interface) {
            return true;
        }
        if (language == "csharp" && (of_interface ? !is_interface(in_.facts_, scope) : unsaid)) {
            return true; // what an interface holds is public, for the interfaces built on it
        }
        return shown == extract::Visibility::private_;
    });
}

Outcome InheritedTypes::named(std::string_view text, RefContext context, std::uint32_t enclosing) {
    if (enclosing == extract::kNone || !inherits_types(in_.self_.language)) {
        return {};
    }
    // Most names are of no class's type, and nothing more is asked for them. Of a name with
    // more definitions than are looked through, that is not known.
    const auto name = in_.consult(text);
    if (!too_many(name) &&
        std::ranges::none_of(in_.ws_.names.by_name(name), [&](const NameEntry& e) {
            return e.family == in_.self_.family && extract::names_type(e.kind) &&
                   in_class(in_.rec(e.ref.file).surface(), e.ref.def);
        })) {
        return {};
    }
    const auto& defs = in_.facts_.defs;
    // `class Low : Kit`: what a class inherits is not seen in its own head.
    for (auto scope = context == RefContext::inherit ? defs.parent[enclosing] : enclosing;
         scope != extract::kNone; scope = defs.parent[scope]) {
        const SymRef here{in_.file_, scope};
        const bool declares =
            std::ranges::any_of(in_.self_.by_name.find(name), [&](std::uint32_t d) {
                return defs.parent[d] == scope && extract::names_type(defs.kind[d]);
            });
        const bool of_type = extract::names_type(defs.kind[scope]);
        if (declares ||
            (of_type && !in_.direct_members(here, text, RefContext::type, false).empty())) {
            return {}; // nearer than any base
        }
        if (!of_type || in_.self_.bases.find(scope).empty()) {
            continue;
        }
        auto found = in_.member_of(here, text, RefContext::type, 0);
        drop_unseen(found, scope);
        if (!found.empty()) {
            return Outcome::of(std::move(found), Provenance::resolved);
        }
        // A base that is not proven may be any class of its name.
        for (const auto row : in_.self_.bases.find(scope)) {
            if (in_.proven_base(row)) {
                continue;
            }
            const auto base = in_.consult(in_.self_.base(row).name);
            const auto classes = in_.ws_.names.by_name(base);
            in_.ws_.candidates_examined += classes.size();
            if (too_many(base)) {
                return not_looked_through();
            }
            for (const auto& e : classes) {
                if (e.family == in_.self_.family && extract::names_type(e.kind)) {
                    const auto types = in_.direct_members(e.ref, text, RefContext::type, false);
                    found.insert(found.end(), types.begin(), types.end());
                }
            }
        }
        drop_unseen(found, scope);
        if (!found.empty()) {
            return guess(std::move(found));
        }
    }
    if (const auto owner = in_.self_.language == "swift" ? in_.owner_of(enclosing) : std::nullopt) {
        return guess(
            in_.member_of(*owner, text, RefContext::type, 0)); // `extension Out`: `Out.Kit`
    }
    return {};
}

bool InheritedTypes::only_type(Sid name, SymRef type) const {
    return !too_many(name) &&
           std::ranges::all_of(in_.ws_.names.by_name(name), [&](const NameEntry& e) {
               return e.family != in_.self_.family || !extract::names_type(e.kind) || e.ref == type;
           });
}

bool InheritedTypes::leaves_doubt(std::string_view name, SymRef found, std::uint32_t enclosing) {
    const auto inherited = named(name, RefContext::type, enclosing);
    if (inherited.kind == Outcome::Kind::none) {
        return false;
    }
    if (inherited.targets.size() != 1 || inherited.targets.front() != found) {
        return true;
    }
    return inherited.certain() && !only_type(in_.consult(name), found);
}

} // namespace ulsp::analysis::resolve
