// A bare name in a type or a namespace: what the ones around it declare, from the inside out.
#include "lookup.hpp"
#include "python_scopes.hpp"
#include "records.hpp"
#include "ruby_lookup.hpp"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

bool Lookup::bare_reaches_members(std::uint32_t cls, std::uint32_t enclosing) {
    if (!self_.implicit_self) {
        // Python: in the class body itself (`double = unit * 2`), never in a method.
        return self_.language == "python" && visible_from(cls, enclosing) &&
               !python_class_skipped(facts_.defs, enclosing,
                                     [cls](std::uint32_t p) { return p == cls; });
    }
    // A Ruby class does not see the methods of the one around it.
    return self_.language != "ruby" || owner_of(enclosing) == SymRef{file_, cls};
}

Outcome Lookup::nested(std::string_view text, RefContext context, std::uint32_t enclosing) {
    const auto& defs = facts_.defs;
    for (auto scope = enclosing; scope != extract::kNone; scope = defs.parent[scope]) {
        if (!extract::owns_members(defs.kind[scope]) ||
            (self_.language == "php" && context == RefContext::read &&
             defs.kind[scope] != DefKind::module) ||
            (self_.language == "python" &&
             python_class_skipped(defs, enclosing, [&](std::uint32_t p) { return p == scope; }))) {
            continue; // a method does not see its class body's names bare
        }
        std::string q(facts_.str(defs.qualified_name[scope]));
        q += defs.kind[scope] == DefKind::module ? self_.module_sep : self_.sep;
        q += text;
        const auto qsid = ws_.strings.find(q);
        if (!qsid) {
            continue;
        }
        const bool own = bare_reaches_members(scope, enclosing);
        std::vector<SymRef> found;
        for (const auto& e : ws_.names.by_qname(*qsid)) {
            ++ws_.candidates_examined;
            if (e.family == self_.family && reachable(e) && accepts(context, e.kind) &&
                same_language(e) && (own || !is_member(rec(e.ref.file).surface(), e.ref.def))) {
                found.push_back(e.ref);
            }
        }
        if (self_.language == "ruby") {
            prefer_zeitwerk(ws_, q, found);
        }
        if (auto o = Outcome::of(std::move(found), Provenance::resolved);
            o.kind != Outcome::Kind::none) {
            return o;
        }
    }
    return {};
}

Outcome Lookup::inherited_type(Sid name, RefContext context, std::uint32_t enclosing) {
    const auto language = self_.language;
    if (enclosing == extract::kNone || (language != "java" && language != "csharp" &&
                                        language != "kotlin" && language != "swift")) {
        return {};
    }
    // Most names are of no class's type, and nothing more is asked for them. Of a name with
    // more definitions than are looked through, that is not known.
    constexpr auto kLooked = std::size_t{4} * kCandidateCap;
    const auto entries = ws_.names.by_name(name);
    if (entries.size() <= kLooked && std::ranges::none_of(entries, [&](const NameEntry& e) {
            return e.family == self_.family && extract::names_type(e.kind) &&
                   in_class(rec(e.ref.file).surface(), e.ref.def);
        })) {
        return {};
    }
    const auto& defs = facts_.defs;
    const auto text = ws_.strings.str(name);
    const auto guess = [](std::vector<SymRef> types) {
        auto o = Outcome::of(std::move(types), Provenance::heuristic);
        o.demote();
        return o;
    };
    const auto hide_private = [&](std::vector<SymRef>& types) {
        std::erase_if(types, [&](SymRef type) {
            const auto shown = rec(type.file).surface().defs.visibility[type.def];
            return shown == extract::Visibility::private_ ||
                   (language == "csharp" && shown == extract::Visibility::unspecified);
        });
    };
    // `class Low : Kit`: what a class inherits is not seen in its own head.
    for (auto scope = context == RefContext::inherit ? defs.parent[enclosing] : enclosing;
         scope != extract::kNone; scope = defs.parent[scope]) {
        const SymRef here{file_, scope};
        const bool declares = std::ranges::any_of(self_.by_name.find(name), [&](std::uint32_t d) {
            return defs.parent[d] == scope && extract::names_type(defs.kind[d]);
        });
        const bool of_type = extract::names_type(defs.kind[scope]);
        if (declares || (of_type && !direct_members(here, text, RefContext::type, false).empty())) {
            return {}; // nearer than any base
        }
        if (!of_type || self_.bases.find(scope).empty()) {
            continue;
        }
        auto found = member_of(here, text, RefContext::type, 0);
        hide_private(found);
        if (!found.empty()) {
            return Outcome::of(std::move(found), Provenance::resolved);
        }
        // A base that is not proven may be any class of its name.
        for (const auto row : self_.bases.find(scope)) {
            if (proven_base(row)) {
                continue;
            }
            const auto named = ws_.names.by_name(consult(self_.base(row).name));
            ws_.candidates_examined += named.size();
            if (named.size() > kLooked) {
                Outcome unknown;
                unknown.kind = Outcome::Kind::over_cap;
                return unknown;
            }
            for (const auto& e : named) {
                if (e.family == self_.family && extract::names_type(e.kind)) {
                    const auto types = direct_members(e.ref, text, RefContext::type, false);
                    found.insert(found.end(), types.begin(), types.end());
                }
            }
        }
        hide_private(found);
        if (!found.empty()) {
            return guess(std::move(found));
        }
    }
    if (const auto owner = language == "swift" ? owner_of(enclosing) : std::nullopt) {
        return guess(member_of(*owner, text, RefContext::type, 0)); // `extension Out`: `Out.Kit`
    }
    return {};
}

} // namespace ulsp::analysis::resolve
