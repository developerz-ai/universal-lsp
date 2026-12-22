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
    auto [it, added] = by_value_.try_emplace(fold(value));
    if (added) {
        it->second.value = std::string(value);
        it->second.seen = marks_;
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
        if (e.states.empty()) {
            e.value = std::string(value);
            e.mixed = false;
        } else if (e.value != value) {
            e.mixed = true;
        }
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
    const auto it = by_value_.find(fold(value));
    if (it == by_value_.end()) {
        return; // no item of the value: none to remove, none to update
    }
    auto& e = it->second;
    settle(e);
    if (e.mixed || e.value != value) {
        names = tri_min(names, Tri::maybe); // MSBuild may match another case, or not
    }
    if (op.remove) {
        remove(e.states, names);
    } else {
        update(e.states, op.does, op.names_any, names);
    }
}

void ItemFold::act_any(const ItemOp& op) {
    if (op.remove) {
        ++marks_.remove;
    } else if (op.update) {
        ++(op.does == Tri::no ? marks_.off : op.does == Tri::yes ? marks_.on : marks_.any);
        marks_.made_static += op.names_any ? 1 : 0;
    } else {
        settle(any_);
        any_.states.add({.exists = Tri::maybe, .does = op.does, .may_static = op.names_any});
    }
}

void ItemFold::add(std::string_view value, Tri exists) {
    ItemOp op;
    act(op, value, exists);
}

void ItemFold::settle(Entry& e) const {
    if (e.seen.remove != marks_.remove) {
        remove(e.states, Tri::maybe);
    }
    if (e.seen.off != marks_.off) {
        update(e.states, Tri::no, false, Tri::maybe);
    }
    if (e.seen.on != marks_.on) {
        update(e.states, Tri::yes, false, Tri::maybe);
    }
    if (e.seen.any != marks_.any) {
        update(e.states, Tri::maybe, false, Tri::maybe);
    }
    if (e.seen.made_static != marks_.made_static) {
        e.states.map([](ItemStates::State s) {
            s.may_static = true;
            return s;
        });
    }
    e.seen = marks_;
}

} // namespace ulsp::analysis::resolve
