#include "type_guards.hpp"

#include "analysis/extract/type_hints.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <cstddef>
#include <string>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using extract::RefContext;

/// Checks of one function that are told apart. Each use behind them asks all of them.
constexpr std::size_t kMostGuards = 64;

/// A receiver that is more than a name, whose text says nothing of what it is.
constexpr std::string_view kExpression = "?";

} // namespace

Outcome TypeGuards::narrowed(std::uint32_t ref, Outcome o) {
    const auto& facts = in_.facts_;
    const auto receiver = facts.str(facts.refs.receiver[ref]);
    const auto context = facts.refs.context[ref];
    // `{ till: 1 }` is an object of its own, which nobody has checked: of the type that is written.
    const bool made = receiver == extract::kObjectOfKey && context == RefContext::write;
    const bool asks = !receiver.empty() && receiver != "super" && !made && of_value(context);
    const auto target = by_scope_.empty() || !asks ? std::nullopt : o.definition();
    if (target) {
        const auto name = facts.str(facts.refs.name[ref]);
        const auto& there = in_.rec(target->file);
        const auto owner = there.is_static(target->def)
                               ? extract::kNone // of the class, which no check tells of
                               : there.surface().defs.parent[target->def];
        std::vector<SymRef> others;
        bool crowded = false;
        for (auto scope = facts.refs.enclosing[ref]; owner != extract::kNone;
             scope = facts.defs.parent[scope]) {
            const auto told = by_scope_.find(scope);
            const auto count = told == by_scope_.end() ? 0 : told->second.size();
            crowded = crowded || count > kMostGuards;
            for (std::size_t i = 0; i < count && !crowded; ++i) {
                const auto guard = told->second[i];
                if (!concerns(guard, receiver, {target->file, owner})) {
                    continue;
                }
                for (const auto other : in_.member_of(guard.type, name, context, 0)) {
                    if (other != *target && std::ranges::find(others, other) == others.end()) {
                        others.push_back(other);
                    }
                }
            }
            if (scope == extract::kNone) {
                break;
            }
        }
        if (!others.empty()) {
            others.push_back(*target); // GCC 13 takes an insert in front for a null dereference
            std::ranges::rotate(others, others.end() - 1);
            o = Outcome::of(std::move(others), o.provenance);
        } else if (crowded) {
            o.demote();
        }
    }
    note(ref, o);
    return o;
}

void TypeGuards::note(std::uint32_t ref, const Outcome& o) {
    const auto& refs = in_.facts_.refs;
    if (!o.found() || !of_value(refs.context[ref])) {
        return;
    }
    const auto scope = refs.enclosing[ref];
    const bool checked = refs.checked_against(ref);
    const auto receiver = in_.facts_.str(refs.receiver[ref]);
    for (const auto target : o.targets) {
        if (target.def == extract::kNone) {
            continue;
        }
        // By the record: of a guess each candidate's file would be read.
        const auto& there = in_.rec(target.file);
        if (!checked &&
            !in_.ws_.strings.str(there.def_type[target.def]).starts_with(extract::kTellsType)) {
            continue;
        }
        const auto& facts = there.surface();
        if (checked) {
            if (extract::names_type(facts.defs.kind[target.def])) {
                add(scope, {.type = target, .object = {}});
                continue;
            }
            // `declare const OpenDesk: { new (): OpenDesk }`: the interface beside it.
            const auto name = in_.facts_.str(refs.name[ref]);
            const auto whole = receiver.empty() ? std::string(name)
                                                : std::string(receiver).append(".").append(name);
            for (const auto type : in_.types_named(whole, scope).targets) {
                add(scope, {.type = type, .object = {}});
            }
            continue;
        }
        if (refs.context[ref] != RefContext::call) {
            continue; // `desks.filter(isOpen)` tells of no Desk that has a name here
        }
        auto said = facts.str(facts.defs.type[target.def]);
        said.remove_prefix(extract::kTellsType.size());
        const bool of_this = said.starts_with(extract::kTellsOfThis);
        said.remove_prefix(of_this ? extract::kTellsOfThis.size() : 0);
        const auto object = of_this && receiver != kExpression ? receiver : std::string_view{};
        Lookup in(in_.ws_, target.file, facts, in_.consulted_, in_.stems_);
        while (!said.empty()) {
            const auto name = said.substr(0, said.find(','));
            said.remove_prefix(std::min(name.size() + 1, said.size()));
            for (const auto type : in.types_named(name, target.def).targets) {
                if (type.def != extract::kNone) {
                    add(scope, {.type = type, .object = object});
                }
            }
        }
    }
}

void TypeGuards::add(std::uint32_t scope, const Guard& guard) {
    auto& all = by_scope_[scope];
    if (all.size() <= kMostGuards && std::ranges::find(all, guard) == all.end()) {
        all.push_back(guard);
    }
}

bool TypeGuards::concerns(const Guard& guard, std::string_view receiver, SymRef owner) {
    if (!guard.object.empty() && receiver != kExpression) {
        return guard.object == receiver;
    }
    return built_on(guard.type, owner, built_[{owner.file, owner.def}]);
}

bool TypeGuards::built_on(SymRef type, SymRef owner, Asked<bool>& asked) {
    if (type == owner) {
        return true;
    }
    return once(asked, type, false, [&] {
        const OpenClass open(in_.ws_.classes_open);
        if (open.too_deep()) {
            return true; // not known: a guess
        }
        const auto& record = in_.rec(type.file);
        Lookup there(in_.ws_, type.file, record.surface(), in_.consulted_, in_.stems_);
        return std::ranges::any_of(record.bases.find(type.def), [&](BaseRow row) {
            const auto base = there.proven_base(row);
            return base && built_on(*base, owner, asked);
        });
    });
}

} // namespace ulsp::analysis::resolve
