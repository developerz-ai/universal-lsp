// One item type of a C# project (Compile, Using, ProjectReference) across the
// documents MSBuild reads for it, folded in MSBuild's order to whether an item named
// a given way is left, doing what is modelled. An update acts only on the items that
// exist before it: it never creates one.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_MSBUILD_ITEMS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_MSBUILD_ITEMS_HPP

#include "msbuild.hpp"

#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

/// What the operations `op` names, given what one of its values names.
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

/// Whether `op` names an item, its condition and evaluation counted.
template <class Match>
Tri named(const ItemOp& op, const Match& match) {
    const Tri names = op.evaluable ? names_of(op, match) : Tri::maybe;
    return op.certain ? names : tri_min(names, Tri::maybe);
}

/// One item type of a project, in MSBuild's order: evaluated operations document by
/// document (the defaults, the SDK's items, after Directory.Build.props), then the
/// late ones (a target's, an item definition's). `defaults(q)`: whether the SDK adds
/// an item named `q`; `match(value, q)`: whether an operation's value names `q`;
/// `same(value, u)`: whether it names the item an update's value `u` names.
/// It holds them by reference: one expression, `Items(...).does(q)`, outlives none.
template <class Defaults, class Match, class Same>
class Items {
public:
    Items(std::span<const MsBuildDoc* const, 3> docs, std::vector<ItemOp> MsBuildDoc::*list,
          const Defaults& defaults, const Match& match, const Same& same)
        : docs_(docs), list_(list), defaults_(defaults), match_(match), same_(same) {}

    /// Whether the items left that name `q` do what is modelled.
    Tri does(std::string_view q) const {
        Tri state = Tri::no;
        each([&](const ItemOp* op) {
            if (op == nullptr) {
                state = tri_max(state, defaults_(q));
                return true;
            }
            const Tri names = named(*op, [&](std::string_view v) { return match_(v, q); });
            if (op->update) {
                state = update(state, *op, names);
            } else if (op->remove) {
                state = tri_min(state, tri_not(names));
            } else {
                state = tri_max(state, tri_min(op->names_any ? Tri::maybe : names, op->does));
            }
            return true;
        });
        return state;
    }

private:
    /// `fn(op)` per operation in order, null where the defaults are added; false stops.
    template <class Fn>
    void each(const Fn& fn) const {
        for (const bool late : {false, true}) {
            for (std::size_t i = 0; i < docs_.size(); ++i) {
                if (i == 1 && !late && !fn(nullptr)) {
                    return;
                }
                if (docs_[i] == nullptr) {
                    continue;
                }
                for (const auto& op : (*docs_[i]).*list_) {
                    if (op.late == late && !fn(&op)) {
                        return;
                    }
                }
            }
        }
    }

    /// Whether an item `op`'s value `u` names exists before `op`: an Update creates none.
    Tri present(std::string_view u, const ItemOp* op) const {
        Tri state = Tri::no;
        each([&](const ItemOp* before) {
            if (before == op) {
                return false;
            }
            if (before == nullptr) {
                state = tri_max(state, defaults_(u));
            } else if (!before->update) {
                const Tri names = named(*before, [&](std::string_view v) { return same_(v, u); });
                state = before->remove ? tri_min(state, tri_not(names)) : tri_max(state, names);
            }
            return true;
        });
        return state;
    }

    /// An update of the items it names that exist (`names`: whether it names `q`).
    Tri update(Tri state, const ItemOp& op, Tri names) const {
        Tri exists = op.evaluable ? Tri::no : Tri::maybe; // unevaluated: any item may be
        for (std::size_t i = 0; i < op.values.size() && op.evaluable && exists != Tri::yes; ++i) {
            exists = tri_max(exists, present(op.values[i], &op));
        }
        if (tri_min(exists, op.names_any ? Tri::maybe : names) == Tri::no) {
            return state;
        }
        // Static, or an alias perhaps cleared, may turn an item on; an alias set only off.
        return op.names_any || op.does != Tri::no ? Tri::maybe : tri_min(state, Tri::maybe);
    }

    std::span<const MsBuildDoc* const, 3> docs_;
    std::vector<ItemOp> MsBuildDoc::*list_;
    const Defaults& defaults_;
    const Match& match_;
    const Same& same_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_MSBUILD_ITEMS_HPP
