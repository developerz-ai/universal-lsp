// A Kotlin member reached through a path of nested types (`Outer.Inner.f`),
// and the extensions a value may mean instead of a member or a standard function.
#include "lookup.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

namespace {

bool class_like(DefKind kind) {
    return kind == DefKind::class_ || kind == DefKind::interface || kind == DefKind::type ||
           kind == DefKind::module;
}

} // namespace

Outcome Lookup::kotlin_qualified_member(std::string_view type, std::string_view member,
                                        RefContext context, std::uint32_t enclosing) {
    const auto first_dot = type.find('.');
    const auto first = type.substr(0, first_dot);
    const auto lexical = by_name(first, RefContext::type, enclosing);
    if (lexical.certain() && lexical.provenance == Provenance::resolved) {
        auto owner = lexical.targets.front();
        for (auto rest = type.substr(first_dot + 1); !rest.empty();) {
            const auto dot = rest.find('.');
            const auto nested = member_of(owner, rest.substr(0, dot), RefContext::type, 0);
            if (nested.size() != 1) {
                Outcome parked;
                parked.kind = Outcome::Kind::parked;
                return parked;
            }
            owner = nested.front();
            if (dot == std::string_view::npos) {
                break;
            }
            rest.remove_prefix(dot + 1);
        }
        auto result = Outcome::of(member_of(owner, member, context, 0), Provenance::heuristic);
        if (result.kind == Outcome::Kind::none) {
            result.kind = Outcome::Kind::parked;
        }
        return result;
    }
    // Use the same source-root search and declaration check as Kotlin imports.
    // A qualified annotation cannot be satisfied by the bound short name.
    const auto resolution = resolve_import(
        {.language = self_.language, .importer = ws_.files.path(file_), .spec = type, .bound = {}},
        ws_);
    for (auto& stem : import_stems(type)) {
        stems_.push_back(std::move(stem));
    }
    const auto leaf = consult(type.substr(type.rfind('.') + 1));
    std::vector<SymRef> owners;
    for (const auto file : resolution.targets) {
        const auto& target = rec(file);
        for (const auto row : target.by_name.find(leaf)) {
            ++ws_.candidates_examined;
            if (class_like(target.surface().defs.kind[row]) && target.declares_import(type, row)) {
                owners.push_back({file, row});
            }
        }
    }
    std::vector<SymRef> members;
    if (owners.size() == 1) {
        members = member_of(owners.front(), member, context, 0);
    }
    auto result = Outcome::of(std::move(members), Provenance::heuristic);
    if (result.kind == Outcome::Kind::none) {
        result.kind = Outcome::Kind::parked;
    }
    return result;
}

bool Lookup::kotlin_extensions(std::vector<SymRef>& out, std::string_view type,
                               std::optional<SymRef> cls, std::string_view name,
                               std::uint32_t enclosing) {
    // A class and its bases; `whole` false when a base is not proven, which may be any type.
    struct Ancestry {
        std::vector<SymRef> all;
        bool whole = true;
    };

    const auto ancestry = [&](SymRef of) {
        constexpr std::size_t kMost = 16; // a hierarchy, not a cycle in broken source
        Ancestry known{.all = {of}};
        for (std::size_t i = 0; i < known.all.size(); ++i) {
            const auto& o = rec(known.all[i].file);
            Lookup there(ws_, known.all[i].file, o.surface(), consulted_, stems_);
            for (const auto r : o.bases.find(known.all[i].def)) {
                const auto base = known.all.size() < kMost ? there.proven_base(r) : std::nullopt;
                known.whole = known.whole && base.has_value();
                if (base && std::ranges::find(known.all, *base) == known.all.end()) {
                    known.all.push_back(*base);
                }
            }
        }
        return known;
    };
    const auto takes = [](const Ancestry& a, SymRef t) {
        return !a.whole || std::ranges::find(a.all, t) != a.all.end();
    };
    const auto extensions = ws_.names.extensions(consult(name));
    if (extensions.empty()) {
        return false;
    }
    const auto value = cls ? std::optional<Ancestry>(ancestry(*cls)) : std::nullopt;
    // Where the call is: the definitions around it, innermost first, and what
    // each class of those is.
    std::vector<std::uint32_t> around;
    std::vector<Ancestry> classes;
    for (auto p = enclosing; p != extract::kNone; p = facts_.defs.parent[p]) {
        around.push_back(p);
        if (class_like(facts_.defs.kind[p])) {
            classes.push_back(ancestry({file_, p}));
        }
    }
    bool any = false;
    for (const auto e : extensions) {
        ++ws_.candidates_examined;
        const auto& r = rec(e.file);
        if (r.family != self_.family) {
            continue;
        }
        const auto& facts = r.surface();
        // One written in a function is seen only in it; one in a class, in it
        // or in a class that may derive from it.
        const auto parent = facts.defs.parent[e.def];
        if (parent != extract::kNone &&
            !(e.file == file_ && std::ranges::find(around, parent) != around.end()) &&
            !(class_like(facts.defs.kind[parent]) &&
              std::ranges::any_of(classes,
                                  [&](const auto& c) { return takes(c, {e.file, parent}); }))) {
            continue;
        }
        // `fun C.apply()`: of a receiver its name is qualified by, which a
        // value of another class proven not to be one cannot take. Any other
        // (`fun <T> Box<T>.apply()`, one in a class) may take any value.
        const auto q = facts.str(facts.defs.qualified_name[e.def]);
        const auto parent_q = parent == extract::kNone
                                  ? std::string_view{}
                                  : facts.str(facts.defs.qualified_name[parent]);
        if (const auto cut = q.rfind('.');
            value && cut != std::string_view::npos && q.substr(0, cut) != parent_q &&
            q.substr(0, cut).substr(q.substr(0, cut).rfind('.') + 1) != type) {
            Lookup there(ws_, e.file, facts, consulted_, stems_);
            auto p = graph::Provenance::resolved;
            const auto receiver = there.type_named(q.substr(0, cut), parent, p);
            if (receiver && p == graph::Provenance::resolved && !takes(*value, *receiver)) {
                continue;
            }
        }
        if (std::ranges::find(out, e) == out.end()) {
            out.push_back(e);
            any = true;
        }
    }
    return any;
}

} // namespace ulsp::analysis::resolve
