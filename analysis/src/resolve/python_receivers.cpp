// What a member is read on in Python: `till.open()`, `shop.tills.open()`, `Low().open()` of a class
// whose base is a guess.
#include "lookup.hpp"
#include "python_exports.hpp"
#include "python_name.hpp"
#include "python_super.hpp"
#include "python_uses.hpp"
#include "records.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::RefContext;

std::vector<SymRef> PythonUses::of_stand_in(std::string_view name, RefContext context) const {
    std::vector<SymRef> found;
    const auto sid = in_.ws_.strings.find(name); // of this file alone: nothing to wait for
    const auto rows = sid ? in_.self_.by_name.find(*sid) : std::span<const std::uint32_t>{};
    if (rows.size() > kCandidateCap) {
        return found;
    }
    const auto& defs = in_.facts_.defs;
    for (const auto row : rows) {
        const auto owner = defs.parent[row];
        if (owner != extract::kNone && extract::names_type(defs.kind[owner]) &&
            accepts(context, defs.kind[row])) {
            found.push_back({in_.file_, row});
        }
    }
    return found;
}

Outcome PythonUses::or_assigned(Outcome o, std::string_view receiver, std::string_view name,
                                RefContext context, std::uint32_t enclosing) {
    const auto first = receiver.substr(0, receiver.find('.'));
    const auto bound = in_.consult(first);
    std::vector<std::uint32_t> held;
    const auto rows = in_.imports_in_view(bound, enclosing, held);
    if (!rows.empty() && of_module(bound, rows.front()) &&
        !in_.held_in_function(first, enclosing)) {
        // `class Till` below the import: the statements at the top say which of the two it is.
        const auto* has = this->bound(bound, context, enclosing);
        // Of one variable above the import nobody says which of its values it has there.
        const auto variable = [&](SymRef def) {
            return extract::keeps_its_values(in_.rec(def.file).surface().defs.kind[def.def]);
        };
        if (has == nullptr ||
            (has->one() && (o.found() || std::ranges::none_of(has->defs, variable)))) {
            return o;
        }
    }
    o.demote();
    if (rows.empty()) {
        return o;
    }
    const auto& facts = in_.facts_;
    auto certain = graph::Provenance::resolved;
    const auto made =
        facts.binding_at(in_.bindings_around(bound, enclosing), enclosing, in_.at_).row;
    const auto cls = made && first == receiver
                         ? in_.type_named(facts.str(facts.bindings.type[*made]), enclosing, certain)
                         : std::optional<SymRef>{};
    if (!cls && o.kind == Outcome::Kind::external) {
        // `json = other()`: whichever `loads` the workspace has says nothing of it, but that of a
        // class right here, `db = _Db()`.
        auto here =
            Outcome::of(first == receiver ? of_stand_in(name, context) : std::vector<SymRef>{},
                        graph::Provenance::heuristic);
        here.demote();
        return here.found() ? here : o;
    }
    auto both = cls ? in_.member_of(*cls, name, context, 0)
                    : in_.global(in_.consult(name), context, true, false, enclosing).targets;
    both.insert(both.end(), o.targets.begin(), o.targets.end());
    auto either = Outcome::of(std::move(both), graph::Provenance::heuristic);
    either.demote();
    return either.found() ? either : o; // more than are listed: the import's alone
}

bool PythonUses::typed_here(std::string_view receiver, RefContext context,
                            std::uint32_t enclosing) {
    const auto first = receiver.substr(0, receiver.find('.'));
    if (first.empty() || first.front() == '?') {
        return true;
    }
    const auto sid = in_.ws_.strings.intern(first);
    if (const auto& its = python_name(in_.ws_, in_.file_, sid); !its.defined && !its.given) {
        return true; // the type is of another scope, or of an `isinstance`
    }
    if (in_.held_in_function(first, enclosing)) {
        return true;
    }
    in_.consulted_.insert(sid);
    const auto* has = bound(sid, context, enclosing);
    if (has == nullptr || (has->given && has->empty() && has->folders == 0)) {
        return true;
    }
    return has->one() && has->modules.empty() &&
           std::ranges::all_of(has->defs, [&](SymRef def) { return def.file == in_.file_; });
}

Outcome PythonUses::or_typed(Outcome typed, const Outcome& named) {
    auto all = std::move(typed.targets);
    std::ranges::copy_if(named.targets, std::back_inserter(all),
                         [&](SymRef t) { return std::ranges::find(all, t) == all.end(); });
    auto either = Outcome::of(std::move(all), graph::Provenance::heuristic);
    either.demote();
    return either.found() ? either : named;
}

Outcome PythonUses::or_inherited(Outcome o, std::string_view type, std::string_view name,
                                 RefContext context, std::uint32_t enclosing) {
    auto named = in_.types_named(type, enclosing);
    const bool proven = named.certain() && named.provenance == graph::Provenance::resolved;
    if (o.kind == Outcome::Kind::external && !proven) {
        return o; // `lib.Point.open()`, whichever Point is here
    }
    // Of several each: `except ImportError: class Till: ..` beside the library's.
    auto classes = std::move(named.targets);
    std::erase_if(classes, [&](SymRef each) {
        return each.def == extract::kNone ||
               !extract::names_type(in_.rec(each.file).surface().defs.kind[each.def]);
    });
    auto either = of_guessed_bases(std::move(classes), false, name, context);
    return either.found() ? either : o;
}

Outcome PythonUses::or_above(const Outcome& o, SymRef owner, std::string_view name,
                             RefContext context) {
    auto either = of_guessed_bases({owner}, true, name, context);
    return either.found() ? either : o;
}

Outcome PythonUses::of_guessed_bases(std::vector<SymRef> classes, bool above, std::string_view name,
                                     RefContext context) {
    constexpr std::size_t most = 32; // classes; more are no list of candidates
    classes = in_own_order(in_.ws_, std::move(classes));
    std::vector<SymRef> found;
    const auto add = [](std::vector<SymRef>& all, std::span<const SymRef> more) {
        std::ranges::copy_if(more, std::back_inserter(all), [&](SymRef each) {
            return std::ranges::find(all, each) == all.end();
        });
    };
    for (std::size_t next = 0; next < classes.size() && next < most; ++next) {
        const auto each = classes[next];
        const auto own = above && next == 0 ? std::vector<SymRef>{}
                                            : in_.direct_members(each, name, context, false);
        add(found, own);
        if (own.empty()) { // else it hides those above
            add(classes, in_own_order(in_.ws_, in_.python_super().named_bases(each)));
        }
    }
    auto either = Outcome::of(std::move(found), graph::Provenance::heuristic);
    either.demote();
    return either;
}

const Workspace::ExportWalk& PythonUses::attribute(FileId module, Sid name, std::uint32_t at) {
    if (module == in_.file_ && python_name(in_.ws_, module, name).crowded) {
        return untold();
    }
    // Of another module it is the same wherever at the top this one asks.
    const auto own = module == in_.file_ ? between(name, at) : at == extract::kNone ? at : 0;
    const std::array files{module, in_.file_};
    const WalkAsked key{.files = files, .name = name, .at = own};
    auto known = in_.ws_.export_walks.find(key);
    if (known == in_.ws_.export_walks.end()) {
        auto walk = python_attribute(in_.ws_, in_.file_, module, name, own);
        known = in_.ws_.export_walks.emplace(WalkKey(key), std::move(walk)).first;
    }
    return in_.asked(known->second);
}

Outcome PythonUses::read(FileId module, std::string_view name, RefContext context,
                         std::uint32_t at) {
    const auto sid = in_.consult(name);
    const bool plain = at == extract::kNone || defines(module, sid);
    auto o = plain ? in_.in_exports(std::span(&module, 1), name, context)
                   : in_.of_walk(attribute(module, sid, at), context);
    if (context == RefContext::call && !o.certain()) { // `run = wrap(..)`
        const auto& has = plain ? in_.exported(std::array{module}, sid, extract::kNone)
                                : attribute(module, sid, at);
        if (auto value = in_.of_walk(has, RefContext::read, true); value.found()) {
            return value;
        }
    }
    return o;
}

PythonUses::Reached PythonUses::reached(const Workspace::ExportWalk& first, bool lacks,
                                        std::string_view path, std::uint32_t at) {
    Reached out{.defs = first.defs,
                .modules = first.modules,
                .sure = first.one(lacks),
                .outside = first.outside()};
    const auto add = [](auto& all, const auto& more) {
        std::ranges::copy_if(more, std::back_inserter(all), [&](const auto& each) {
            return std::ranges::find(all, each) == all.end();
        });
    };
    bool folder = first.folders != 0 && first.modules.empty();
    for (auto dot = path.find('.'); dot != std::string_view::npos;) {
        const auto next = path.find('.', dot + 1);
        Reached step;
        step.sure = out.sure && out.defs.empty();
        step.outside = out.defs.empty();
        if (folder) { // which has no name of its own
            step.modules = python_module(in_.ws_, in_.file_, path.substr(0, next));
            folder = step.modules.empty();
        } else if (out.modules.empty()) { // an attribute of a class, or a library's
            step.outside = out.outside;
            return step;
        }
        const auto name =
            path.substr(dot + 1, next == std::string_view::npos ? next : next - dot - 1);
        for (const auto module : out.modules) {
            const auto& its = attribute(module, in_.consult(name), at);
            add(step.defs, its.defs);
            add(step.modules, its.modules);
            step.sure = step.sure && its.one();
            step.outside = step.outside && its.outside();
        }
        out = std::move(step);
        dot = next;
    }
    out.outside = out.outside && out.defs.empty() && out.modules.empty() && !folder;
    return out;
}

Outcome PythonUses::member(Outcome o, std::string_view receiver, std::string_view name,
                           RefContext context, std::uint32_t enclosing, bool lacks) {
    const auto dot = receiver.find('.');
    const auto first = receiver.substr(0, dot);
    const auto sid = in_.ws_.strings.intern(first);
    // Most are `self`, a variable or a class of the file: nothing that the module says is another,
    // and nobody else has a say.
    if (const auto& its = python_name(in_.ws_, in_.file_, sid);
        !its.imported && !its.of_package && !its.in_arms && in_.self_.star_exports.empty() &&
        its.only_defined == (its.defined || its.given)) {
        return o;
    }
    if (in_.held_in_function(first, enclosing)) { // `def f(till: Till): till.open()`
        return o;
    }
    in_.consulted_.insert(sid);
    const auto* has = bound(sid, context, enclosing);
    if (has == nullptr) { // of a module that has more to say of it, or that has the next of a path
        const auto module = module_called(sid, enclosing);
        const bool found = o.found() || context != RefContext::call; // else one of two variables
        if (!module ||
            (dot == std::string_view::npos && found && defines(*module, in_.consult(name)))) {
            return o;
        }
        has = &statements(sid, context, enclosing);
    }
    if (has == &untold()) {
        o.demote();
        return o;
    }
    const auto at = context == RefContext::type
                        ? extract::kNone
                        : extract::runs_at(in_.self_.surface(), in_.at_, enclosing);
    const auto on = reached(*has, lacks, receiver, at);
    std::vector<SymRef> all;
    bool sure = on.sure;
    const auto take = [&](const Outcome& its) {
        std::ranges::copy_if(its.targets, std::back_inserter(all),
                             [&](SymRef t) { return std::ranges::find(all, t) == all.end(); });
        sure = sure && its.certain();
    };
    for (const auto def : on.defs) {
        if (extract::names_type(in_.rec(def.file).surface().defs.kind[def.def])) {
            take(Outcome::of(in_.called_on(def, name, context), graph::Provenance::resolved));
        } else {
            const auto value = Outcome::of({def}, graph::Provenance::resolved);
            take(in_.held_member(value, name, context));
        }
    }
    for (const auto module : on.modules) {
        take(read(module, name, context, at));
    }
    const bool whole = dot == std::string_view::npos;
    if (whole && has->valued && !lacks && !all.empty() &&
        python_name(in_.ws_, in_.file_, sid).given) { // `run = _Stand()` beside the file run.py
        take(Outcome::of(of_stand_in(name, context), graph::Provenance::heuristic));
    }
    if (all.empty()) {
        if (on.outside) { // whichever has the name here
            o = {};
            o.kind = Outcome::Kind::external;
        } else if (whole && has->handed && o.kind == Outcome::Kind::external) {
            // `from lib import run`, and below it the value that a module here gives `run`.
            o = in_.global(in_.consult(name), context, true, false, enclosing);
            o.demote();
        } else if (o.found()) {
            o.demote();
        }
        return o;
    }
    auto out = Outcome::of(std::move(all), graph::Provenance::resolved);
    if (!sure) {
        out.demote();
    }
    return out;
}

Outcome PythonUses::held(Outcome o, std::string_view receiver, RefContext context,
                         std::uint32_t enclosing, bool whole) {
    if (!o.found()) {
        return o;
    }
    const auto sid = in_.consult(receiver);
    const auto* has = bound(sid, context, enclosing);
    if (has == nullptr) {
        if (!whole ||
            std::ranges::all_of(o.targets, [&](SymRef t) { return t.file == in_.file_; })) {
            return o;
        }
        has = &statements(sid, context, enclosing);
    }
    if (whole && has->outside()) { // the library's, whichever class is called so here
        o = {};
        o.kind = Outcome::Kind::external;
        return o;
    }
    const auto there = [&](SymRef t) {
        return std::ranges::find(has->modules, t.file) != has->modules.end() ||
               std::ranges::find(has->defs, t.file, &SymRef::file) != has->defs.end();
    };
    if (!has->one() || !std::ranges::all_of(o.targets, there)) {
        o.demote();
    }
    return o;
}

} // namespace ulsp::analysis::resolve
