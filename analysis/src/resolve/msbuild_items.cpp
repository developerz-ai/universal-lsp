#include "msbuild_items.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {
namespace {

/// The index key of an item value: values that differ in case only share one.
std::string fold(std::string_view value) {
    std::string out(value);
    std::ranges::transform(out, out.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
    });
    return out;
}

/// What an item does after an update that leaves it doing `to` (`yes`: its metadata
/// left as it was, or set to what does it; `no`: set to what does not), from `does`.
Tri updated(Tri to, Tri does) {
    return to == Tri::no ? Tri::no : to == Tri::yes && does == Tri::yes ? Tri::yes : Tri::maybe;
}

Tri join(Tri a, Tri b) {
    return a == b ? a : Tri::maybe;
}

/// An update of the items in `states`, `names`: whether it names them.
void update(ItemStates& states, Tri to, bool made_static, Tri names) {
    states.map([&](ItemStates::State s) {
        const Tri d = updated(to, s.does);
        s.does = names == Tri::yes ? d : join(s.does, d);
        s.may_static = s.may_static || made_static;
        return s;
    });
}

void remove(ItemStates& states, Tri names) {
    states.map([&](ItemStates::State s) {
        s.exists = tri_min(s.exists, tri_not(names));
        return s;
    });
}

bool glob(std::string_view v) {
    return v.find_first_of("*?") != std::string_view::npos;
}

} // namespace

void ItemStates::add(State s) noexcept {
    if (s.exists != Tri::no) {
        bits_ |= 1U << ((static_cast<unsigned>(s.exists) * 6) +
                        (static_cast<unsigned>(s.does) * 2) + (s.may_static ? 1U : 0U));
    }
}

Exclusions::Exclusions(const std::vector<std::string>& excludes) {
    for (const auto& x : excludes) {
        glob_ = glob_ || glob(x);
        exact_.insert(x);
        folded_.insert(fold(x));
    }
}

Tri Exclusions::of(std::string_view v) const {
    if (exact_.contains(v)) {
        return Tri::yes;
    }
    return glob_ || folded_.contains(fold(v)) ? Tri::maybe : Tri::no;
}

ItemFold::Entry& ItemFold::entry(std::string_view value) {
    auto [it, added] = by_value_.try_emplace(std::string(value));
    if (added) {
        it->second.seen = marks_;
        it->second.in_any_case = &any_case_[fold(value)];
        it->second.seen_in_any_case = *it->second.in_any_case;
    }
    return it->second;
}

void ItemFold::act(const ItemOp& op, std::string_view value, Tri names) {
    if (!op.certain) {
        names = tri_min(names, Tri::maybe);
    }
    if (names == Tri::no) {
        return;
    }
    if (!op.remove && !op.update) {
        auto& e = entry(value);
        settle(e);
        e.states.add({.exists = names, .does = op.does, .may_static = op.names_any});
        return;
    }
    // An item of a value not known may be this value's.
    settle(any_);
    if (op.remove) {
        remove(any_.states, Tri::maybe);
    } else {
        update(any_.states, op.does, op.names_any, Tri::maybe);
    }
    const auto cased = any_case_.find(fold(value));
    if (cased == any_case_.end()) {
        return; // no item of the value: none to remove, none to update
    }
    const auto exact = by_value_.find(std::string(value));
    if (exact != by_value_.end()) {
        settle(exact->second);
    }
    note(cased->second, op); // MSBuild may match another case, or not
    if (exact != by_value_.end()) {
        auto& e = exact->second;
        if (op.remove) {
            remove(e.states, names);
        } else {
            update(e.states, op.does, op.names_any, names);
        }
        e.seen_in_any_case = cased->second; // to its own spelling, just done
    }
}

void ItemFold::note(Marks& marks, const ItemOp& op) noexcept {
    if (op.remove) {
        ++marks.remove;
        return;
    }
    ++(op.does == Tri::no ? marks.off : op.does == Tri::yes ? marks.on : marks.any);
    marks.made_static += op.names_any ? 1 : 0;
}

void ItemFold::act_any(const ItemOp& op) {
    if (op.remove || op.update) {
        note(marks_, op);
    } else {
        settle(any_);
        any_.states.add({.exists = Tri::maybe, .does = op.does, .may_static = op.names_any});
    }
}

void ItemFold::add(std::string_view value, Tri exists) {
    ItemOp op;
    act(op, value, exists);
}

void ItemFold::catch_up(ItemStates& states, Marks& seen, const Marks& marks) {
    if (seen.remove != marks.remove) {
        remove(states, Tri::maybe);
    }
    if (seen.off != marks.off) {
        update(states, Tri::no, false, Tri::maybe);
    }
    if (seen.on != marks.on) {
        update(states, Tri::yes, false, Tri::maybe);
    }
    if (seen.any != marks.any) {
        update(states, Tri::maybe, false, Tri::maybe);
    }
    if (seen.made_static != marks.made_static) {
        states.map([](ItemStates::State s) {
            s.may_static = true;
            return s;
        });
    }
    seen = marks;
}

void ItemFold::settle(Entry& e) const {
    catch_up(e.states, e.seen, marks_);
    if (e.in_any_case != nullptr) {
        catch_up(e.states, e.seen_in_any_case, *e.in_any_case);
    }
}

} // namespace ulsp::analysis::resolve
