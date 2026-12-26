#include "closed_sets.hpp"

#include "counted_calls.hpp"
#include "records.hpp"

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

/// The languages where the first scope that has a name has all it can mean. In the others a call
/// that none of the overloads takes goes on: to a library's extension (Kotlin's `x.run {}`), to
/// another module's function (Swift). C, C++, Rust and Ruby say it where they look up.
bool first_scope_decides(std::string_view language) {
    constexpr std::array languages{
        std::string_view{"csharp"},     std::string_view{"elixir"},  std::string_view{"erlang"},
        std::string_view{"go"},         std::string_view{"haskell"}, std::string_view{"java"},
        std::string_view{"javascript"}, std::string_view{"lua"},     std::string_view{"luau"},
        std::string_view{"php"},        std::string_view{"python"},  std::string_view{"tsx"},
        std::string_view{"typescript"},
    };
    return std::ranges::find(languages, language) != languages.end();
}

/// One that was certain and is no more is a candidate too, and may be none (Outcome::demote).
bool several(const Outcome& o) {
    return o.kind == Outcome::Kind::candidates && !o.in_doubt;
}

} // namespace

bool ClosedSets::one_name(const Lookup& lookup, std::span<const SymRef> targets) {
    const auto whole = [&](SymRef t) { return lookup.rec(t.file).def_qname[t.def]; };
    return std::ranges::all_of(targets, [&](SymRef t) {
        return t.def != extract::kNone && whole(t) == whole(targets.front()) &&
               lookup.rec(t.file).language == lookup.rec(targets.front().file).language &&
               same_function(lookup.ws_, t, targets.front());
    });
}

bool ClosedSets::of_every_object(SymRef target) const {
    const auto& there = lookup_.rec(target.file).surface();
    const auto name = there.str(there.defs.name[target.def]);
    return name == "equals" || name == "Equals" || name == "wait";
}

bool ClosedSets::bases_known(SymRef cls) const {
    Asked<bool> asked;
    return bases_known(cls, asked);
}

bool ClosedSets::bases_known(SymRef cls, Asked<bool>& asked) const {
    return once(asked, cls, true, [&] {
        auto& ws = lookup_.ws_;
        const auto& record = lookup_.rec(cls.file);
        lookup_.consulted_.insert(record.def_name[cls.def]); // another of it may come or go
        const OpenClass open(ws.classes_open);
        const auto places = ws.names.by_qname(record.def_qname[cls.def]);
        if (open.too_deep() || std::ranges::count_if(places, [&](const NameEntry& e) {
                                   ws.candidates_examined.step();
                                   return extract::names_type(e.kind) &&
                                          e.family == record.family &&
                                          lookup_.rec(e.ref.file).package == record.package;
                               }) > 1) {
            return false; // another part of it may name one more
        }
        Lookup there(ws, cls.file, record.surface(), lookup_.consulted_, lookup_.stems_);
        return std::ranges::all_of(record.bases.find(cls.def), [&](BaseRow row) {
            const auto base = record.base(row).guarded ? std::nullopt : there.proven_base(row);
            return base && (*base == cls || bases_known(*base, asked));
        });
    });
}

void ClosedSets::of_scope(Outcome& o, std::uint32_t enclosing) const {
    if (!several(o) || !first_scope_decides(lookup_.self_.language) ||
        !one_name(lookup_, o.targets)) {
        return;
    }
    // What a type around the reference inherits is nearer than what is outside of it.
    const auto& defs = lookup_.facts_.defs;
    for (auto scope = enclosing; scope != extract::kNone; scope = defs.parent[scope]) {
        if (extract::names_type(defs.kind[scope]) && !bases_known({lookup_.file_, scope})) {
            return;
        }
    }
    o.closed = !of_every_object(o.targets.front());
}

void ClosedSets::of_members(Outcome& o, SymRef cls) const {
    const auto language = lookup_.self_.language;
    // A call that no method of a C# class takes may be of an extension.
    if (several(o) && first_scope_decides(language) && language != "csharp" &&
        one_name(lookup_, o.targets) && bases_known(cls)) {
        o.closed = !of_every_object(o.targets.front());
    }
}

void ClosedSets::of_module(Outcome& o) const {
    const auto module = [&](SymRef t) {
        return std::pair(t.file, lookup_.rec(t.file).surface().defs.parent[t.def]);
    };
    o.closed = several(o) && first_scope_decides(lookup_.self_.language) &&
               one_name(lookup_, o.targets) && std::ranges::all_of(o.targets, [&](SymRef t) {
                   return module(t) == module(o.targets.front());
               });
}

void ClosedSets::of_places(Outcome& o) const {
    o.closed =
        several(o) && one_name(lookup_, o.targets) && std::ranges::all_of(o.targets, [&](SymRef t) {
            const auto kind = lookup_.rec(t.file).surface().defs.kind[t.def];
            return extract::names_type(kind) || kind == extract::DefKind::module;
        });
}

void ClosedSets::of_path(Outcome& o) const {
    of_places(o);
    if (o.closed) {
        return;
    }
    of_module(o);
    if (!o.closed) {
        return;
    }
    const auto front = o.targets.front();
    const auto& defs = lookup_.rec(front.file).surface().defs;
    const auto parent = defs.parent[front.def];
    o.closed = parent != extract::kNone && extract::names_type(defs.kind[parent]) &&
               bases_known({front.file, parent});
}

} // namespace ulsp::analysis::resolve
