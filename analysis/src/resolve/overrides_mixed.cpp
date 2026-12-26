// A method of a mixin that runs instead of one of the class it is mixed into: `delete` of `trait
// SoftDeletes` where `class User extends Model { use SoftDeletes; }`. Neither the trait nor
// `Model` names the other: the class that has both ties them.
#include "analysis/parse/time_limit.hpp"
#include "asked.hpp"
#include "overrides.hpp"
#include "ruby_lookup.hpp"

#include <algorithm>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::kNone;
using extract::Mixin;

bool Overrides::of_a_mixin(std::uint32_t def) const {
    const auto& defs = facts_.defs;
    const auto parent = defs.parent[def];
    if (parent == kNone || defs.kind[def] != DefKind::method || self_.is_quoted(def)) {
        return false;
    }
    if (self_.language == "ruby") {
        // What a class has by `extend`, nobody else gives it.
        return defs.kind[parent] == DefKind::module && !self_.is_static(def);
    }
    return (defs.modifiers[parent] & extract::modifier::mixin) != 0 && may_override(def);
}

void Overrides::of_mixins() {
    std::set<std::tuple<std::uint32_t, FileId, std::uint32_t>> known;
    for (const auto& e : out_) {
        if (e.kind == graph::EdgeKind::overrides) {
            known.emplace(e.from_def, e.to.file, e.to.def);
        }
    }
    const auto& defs = facts_.defs;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        parse::TimeLimit::check();
        if (!of_a_mixin(d)) {
            continue;
        }
        const auto name = self_.def_name[d];
        lookup_.consulted_.insert(name);
        if (ws_.names.by_name(name).size() < 2) {
            continue; // nothing else is called that
        }
        const SymRef mixin{file_, defs.parent[d]};
        const auto text = facts_.str(defs.name[d]);
        std::vector<SymRef> found;
        bool sure = true;
        if (self_.language == "ruby") {
            auto o = lookup_.ruby().super_call(mixin, text, false);
            sure = o.certain();
            found = std::move(o.targets);
        } else {
            std::set<Key> asked;
            found = beside_trait(mixin, text, asked);
        }
        for (const auto to : found) {
            if (to != SymRef{file_, d} &&
                extract::callable(rec(to.file).surface().defs.kind[to.def]) &&
                known.emplace(d, to.file, to.def).second) {
                edge(d, to, sure);
            }
        }
    }
}

std::vector<SymRef> Overrides::beside_trait(SymRef trait, std::string_view name,
                                            std::set<Key>& asked) {
    std::vector<SymRef> out;
    const OpenClass open(ws_.classes_open);
    if (open.too_deep() || !asked.insert({trait.file, trait.def}).second) {
        return out;
    }
    const auto& facts = rec(trait.file).surface();
    const auto users =
        ws_.included(self_.family, lookup_.consult(facts.str(facts.defs.name[trait.def])));
    constexpr std::size_t kMostUsers = 256; // far past a trait's; a class of the name may have more
    for (const auto& use : users.first(std::min(users.size(), kMostUsers))) {
        ws_.candidates_examined.step();
        const auto& there = rec(use.file);
        const SymRef user{use.file, there.base(use.base).enclosing};
        if (there.base(use.base).mixin == Mixin::none || user.def == kNone) {
            continue; // `extends`
        }
        Lookup in(ws_, use.file, there.surface(), lookup_.consulted_, lookup_.stems_);
        if (in.proven_base(use.base) != trait) {
            continue;
        }
        lookup_.consult(there.surface().str(there.surface().defs.name[user.def]));
        if (std::ranges::any_of(there.by_name.find(lookup_.consult(name)), [&](std::uint32_t row) {
                return there.surface().defs.parent[row] == user.def;
            })) {
            continue; // its own goes before the trait's
        }
        for (const auto row : there.bases.find(user.def)) {
            // What a class has from its base, a trait's method goes before.
            const auto base =
                there.base(row).mixin == Mixin::none ? in.proven_base(row) : std::nullopt;
            const auto members =
                base ? in.find_member(*base, name, extract::RefContext::call, 0) : std::nullopt;
            if (members) {
                out.insert(out.end(), members->begin(), members->end());
            }
        }
        const auto further = beside_trait(user, name, asked); // a trait that uses this one
        out.insert(out.end(), further.begin(), further.end());
    }
    std::ranges::sort(out, {}, [](SymRef s) { return std::pair(s.file, s.def); });
    const auto twice = std::ranges::unique(out);
    out.erase(twice.begin(), twice.end());
    return out;
}

} // namespace ulsp::analysis::resolve
