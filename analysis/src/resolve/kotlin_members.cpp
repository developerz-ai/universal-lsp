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

bool Lookup::kotlin_extensions(std::string_view type, std::uint32_t enclosing,
                               std::string_view name, std::vector<SymRef>* out) {
    // One conservative rule, whatever the extension's file, visibility or imports: it
    // may be meant unless its receiver is proven another class than the value's.
    const auto extensions = ws_.names.extensions(consult(name));
    if (extensions.empty()) {
        return false;
    }
    // The value's own hierarchy, by name: a library type's is its name alone.
    constexpr std::size_t kMost = 16; // a hierarchy, not a cycle in broken source
    std::vector<std::string_view> hierarchy{type.substr(type.rfind('.') + 1)};
    bool open = false; // a base not proven: any named receiver may be it
    auto p = Provenance::resolved;
    if (const auto cls = type_named(type, enclosing, p); cls && p == Provenance::resolved) {
        std::vector<SymRef> all{*cls};
        for (std::size_t i = 0; i < all.size(); ++i) {
            const auto& o = rec(all[i].file);
            Lookup there(ws_, all[i].file, o.surface(), consulted_, stems_);
            for (const auto r : o.bases.find(all[i].def)) {
                const auto base = all.size() < kMost ? there.proven_base(r) : std::nullopt;
                open = open || !base;
                if (base && std::ranges::find(all, *base) == all.end()) {
                    all.push_back(*base);
                    const auto& f = rec(base->file).surface();
                    hierarchy.push_back(f.str(f.defs.name[base->def]));
                }
            }
        }
    }
    // `fun C.m()` names its receiver: of the value's hierarchy, `Any`, or any where a
    // base is not proven. Any other (`fun <T> Box<T>.m()`, one written in a class)
    // may take any value.
    const auto takes = [&](SymRef e) {
        const auto& facts = rec(e.file).surface();
        const auto q = facts.str(facts.defs.qualified_name[e.def]);
        const auto parent = facts.defs.parent[e.def];
        const auto parent_q = parent == extract::kNone
                                  ? std::string_view{}
                                  : facts.str(facts.defs.qualified_name[parent]);
        const auto cut = q.rfind('.');
        if (cut == std::string_view::npos || q.substr(0, cut) == parent_q || open) {
            return true;
        }
        const auto receiver = q.substr(0, cut).substr(q.substr(0, cut).rfind('.') + 1);
        return receiver == "Any" || std::ranges::find(hierarchy, receiver) != hierarchy.end();
    };
    bool any = false;
    const std::size_t full = out == nullptr ? 0 : out->size() + kCandidateCap + 1;
    for (const auto e : extensions) {
        ++ws_.candidates_examined;
        if (rec(e.file).family != self_.family || !takes(e)) {
            continue;
        }
        any = true;
        if (out == nullptr) {
            return true; // asked only whether: the first answers
        }
        out->push_back(e);
        if (out->size() >= full) {
            break; // past the cap: no candidate set either way
        }
    }
    return any;
}

} // namespace ulsp::analysis::resolve
