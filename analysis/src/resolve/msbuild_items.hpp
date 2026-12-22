// One item type of a C# project (Compile, Using, ProjectReference) across the
// documents MSBuild reads for it, folded in MSBuild's order on item IDENTITY: an
// Include adds items of its values, a Remove removes the items of its values, an
// Update changes the metadata of the items of its values that exist, and creates
// none. Each value of a `;` list acts on the items of that value only. What the items
// left then mean (a file compiled, a namespace in scope, an assembly referenced) is
// the caller's question, asked of the final items: a removal of `Ext` removes the item
// `Ext`, never what an item `Ext.C` puts in scope.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_MSBUILD_ITEMS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_MSBUILD_ITEMS_HPP

#include "msbuild.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

/// What an operation `op` names, given what one of its values names: a value it
/// includes, minus what its excludes name.
template <class Match>
Tri names_of(const ItemOp& op, const Match& match) {
    Tri names = Tri::no;
    for (const auto& v : op.values) {
        names = tri_max(names, match(v));
    }
    for (const auto& x : op.excludes) {
        names = tri_min(names, tri_not(match(x)));
    }
    return names;
}

/// `fn(op)` per item operation of one type, in MSBuild's order: evaluated operations
/// document by document (Directory.Build.props, the project, Directory.Build.targets),
/// `defaults()` where the SDK adds its items (after Directory.Build.props), then the
/// late ones (a target's, an item definition's) document by document.
template <class Op, class Defaults>
void in_msbuild_order(std::span<const MsBuildDoc* const, 3> docs,
                      std::vector<ItemOp> MsBuildDoc::*list, const Op& fn,
                      const Defaults& defaults) {
    for (const bool late : {false, true}) {
        for (std::size_t i = 0; i < docs.size(); ++i) {
            if (i == 1 && !late) {
                defaults();
            }
            if (docs[i] == nullptr) {
                continue;
            }
            for (const auto& op : (*docs[i]).*list) {
                if (op.late == late) {
                    fn(op);
                }
            }
        }
    }
}

/// The states the items of one value may be in, as a set: a value may be included
/// more than once, and what is not known is each state it may be. A state: whether
/// the item exists, whether it does what is modelled, whether it may be static. An
/// item that does not exist is no state.
class ItemStates {
public:
    struct State {
        Tri exists;
        Tri does;
        bool may_static;
    };

    bool empty() const noexcept { return bits_ == 0; }

    void add(State s) noexcept;

    /// Every state through `fn`, the ones that no longer exist dropped.
    template <class Fn>
    void map(const Fn& fn) noexcept {
        const auto old = bits_;
        bits_ = 0;
        for (unsigned i = 0; i < kStates; ++i) {
            if ((old & (1U << i)) != 0) {
                add(fn(state(i)));
            }
        }
    }

    template <class Fn>
    void each(const Fn& fn) const {
        for (unsigned i = 0; i < kStates; ++i) {
            if ((bits_ & (1U << i)) != 0) {
                fn(state(i));
            }
        }
    }

private:
    static constexpr unsigned kStates = 3 * 3 * 2;

    static State state(unsigned i) noexcept {
        return {static_cast<Tri>(i / 6), static_cast<Tri>((i / 2) % 3), (i % 2) != 0};
    }

    std::uint32_t bits_ = 0;
};

/// Whether an Include's Exclude list names the item value `v`: an item value is a
/// string, matched exactly; in another case or by a glob, perhaps.
class Exclusions {
public:
    explicit Exclusions(const std::vector<std::string>& excludes);
    Tri of(std::string_view v) const;

private:
    std::unordered_set<std::string_view> exact_;
    std::unordered_set<std::string> folded_;
    bool glob_ = false;
};

/// The items of one type, by value, folded one operation at a time; linear in the
/// operations: an operation finds the items of a value by index. Items are kept by their
/// exact spelling; an update or removal reaches the spellings that differ in case only
/// as `maybe` (MSBuild may match them on Windows), noted once for all of them and applied
/// when each is next read.
class ItemFold {
public:
    ItemFold() = default;
    ~ItemFold() = default;
    // Entries point into `any_case_`: a move keeps its nodes, a copy would not.
    ItemFold(ItemFold&&) = default;
    ItemFold& operator=(ItemFold&&) = default;
    ItemFold(const ItemFold&) = delete;
    ItemFold& operator=(const ItemFold&) = delete;

    /// `op` acting on the items of the value spelt `value`; `names`: whether its value
    /// (its excludes counted) names them. Its condition is counted here.
    void act(const ItemOp& op, std::string_view value, Tri names);
    /// `op` acting on items of any value: its values are not known (a glob, a reference,
    /// a target's, an item definition).
    void act_any(const ItemOp& op);
    /// An item the SDK adds: it does what is modelled, `exists` it is there.
    void add(std::string_view value, Tri exists);

    /// `fn(value, exact, states)` per value with items left. `exact`: every item is
    /// spelt `value`; otherwise (value empty) they may be of any value.
    template <class Fn>
    void each(const Fn& fn) {
        for (auto& [key, b] : by_value_) {
            settle(b);
            fn(std::string_view(key), true, std::as_const(b.states));
        }
        settle(any_);
        fn(std::string_view{}, false, std::as_const(any_.states));
    }

private:
    /// How many operations that may name an entry's items, or not, acted so far, of each
    /// kind: those of unknown values, and those of its value in another case. An entry
    /// applies the ones it has not seen when it is next read (all of them only ever turn a
    /// state toward maybe, in any order to the same end).
    struct Marks {
        std::uint32_t remove = 0;
        std::uint32_t off = 0; // an update that may turn it off
        std::uint32_t on = 0;  // an update that may turn it on, or leave it as it is
        std::uint32_t any = 0; // an update that leaves it unknown
        std::uint32_t made_static = 0;
    };

    struct Entry {
        ItemStates states;
        Marks seen;
        /// The operations on this value in any case, and those of them seen; null for `any_`.
        const Marks* in_any_case = nullptr;
        Marks seen_in_any_case;
    };

    static void note(Marks& marks, const ItemOp& op) noexcept;
    static void catch_up(ItemStates& states, Marks& seen, const Marks& marks);
    void settle(Entry& e) const;
    Entry& entry(std::string_view value);

    std::unordered_map<std::string, Entry> by_value_; // exact spelling
    /// By case-folded value, of the values that have an entry. Entries point into it.
    std::unordered_map<std::string, Marks> any_case_;
    Entry any_;
    Marks marks_;
};

/// The strongest `fn(value, exact, state)` over the items left in `fold`.
template <class Fn>
Tri strongest(ItemFold& fold, const Fn& fn) {
    Tri r = Tri::no;
    fold.each([&](std::string_view value, bool exact, const ItemStates& states) {
        states.each([&](ItemStates::State s) { r = tri_max(r, fn(value, exact, s)); });
    });
    return r;
}

/// The items of the one value `item` left (a Compile item's file, a ProjectReference's
/// project): `match(value)`, whether an operation's value names it; `defaults`, whether
/// the SDK adds it.
template <class Match>
ItemFold fold_one(std::span<const MsBuildDoc* const, 3> docs, std::vector<ItemOp> MsBuildDoc::*list,
                  std::string_view item, Tri defaults, const Match& match) {
    ItemFold fold;
    in_msbuild_order(
        docs, list,
        [&](const ItemOp& op) {
            fold.act(op, item, op.evaluable ? names_of(op, match) : Tri::maybe);
        },
        [&] { fold.add(item, defaults); });
    return fold;
}

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_MSBUILD_ITEMS_HPP
