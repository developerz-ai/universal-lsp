// A method of a mixin that runs instead of one of the class it is mixed into: `delete` of `trait
// SoftDeletes` where `class User extends Model { use SoftDeletes; }`. Neither the trait nor
// `Model` names the other: the class that has both ties them.
#include "analysis/parse/time_limit.hpp"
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
            auto beside = beside_trait(mixin, text, asked);
            if (!beside) {
                ++ws_.records[file_].over_cap;
                continue;
            }
            found = std::move(*beside);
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

std::optional<std::vector<SymRef>> Overrides::beside_trait(SymRef trait, std::string_view name,
                                                           std::set<Key>& asked) {
    std::vector<SymRef> out;
    const Key key{trait.file, trait.def};
    if (asked.contains(key)) {
        return out;
    }
    const auto& facts = rec(trait.file).surface();
    const auto trait_name = lookup_.consult(facts.str(facts.defs.name[trait.def]));
    // Bound distinct traits, not DFS depth: a shared trait can be reached by paths of
    // different lengths. The same reachable set must exhaust the budget in any order.
    constexpr std::size_t kMostTraits = 64;
    if (asked.size() >= kMostTraits) {
        return std::nullopt;
    }
    asked.insert(key);
    const auto included = ws_.included(self_.family, trait_name);
    constexpr std::size_t kMostInclusions = 256;
    if (included.size() > kMostInclusions) {
        return std::nullopt;
    }
    // A nested lookup can join saved files and invalidate the inclusion index's span.
    const std::vector<Inclusion> users(included.begin(), included.end());
    bool complete = true;
    for (const auto& use : users) {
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
            if (!members || members->empty()) {
                continue;
            }
            // Competing PHP methods in one lookup do not prove a target for this base.
            const auto target = members->front();
            if (std::ranges::all_of(*members,
                                    [target](SymRef member) { return member == target; })) {
                out.push_back(target);
            }
        }
        if ((there.surface().defs.modifiers[user.def] & extract::modifier::mixin) == 0) {
            continue;
        }
        const auto further = beside_trait(user, name, asked);
        if (further) {
            out.insert(out.end(), further->begin(), further->end());
        } else {
            // Keep consulting the other branches so edits can invalidate this answer.
            complete = false;
        }
    }
    if (!complete) {
        return std::nullopt;
    }
    std::ranges::sort(out, {}, [](SymRef s) { return std::pair(s.file, s.def); });
    const auto twice = std::ranges::unique(out);
    out.erase(twice.begin(), twice.end());
    return out;
}

} // namespace ulsp::analysis::resolve
