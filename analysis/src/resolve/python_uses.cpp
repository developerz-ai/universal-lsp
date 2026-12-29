#include "python_uses.hpp"

#include "lookup.hpp"
#include "python_exports.hpp"
#include "python_super.hpp"
#include "quoted_programs.hpp"
#include "records.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <optional>
#include <tuple>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;

bool PythonUses::of_instances(SymRef member) const {
    const auto& there = in_.rec(member.file);
    return there.language == "python" &&
           (there.surface().defs.modifiers[member.def] & extract::modifier::handed) != 0;
}

bool PythonUses::declared(std::span<const SymRef> found) const {
    return std::ranges::any_of(found, [&](SymRef member) { return !assigned(member); });
}

bool PythonUses::assigned(SymRef member) const {
    const auto& defs = in_.rec(member.file).surface().defs;
    const auto cls = defs.parent[member.def];
    const auto at = defs.name_range[member.def].bytes.begin;
    // The method it is written in is the last of the class before it.
    const auto& methods = in_.python_super().methods({member.file, cls});
    const auto after = std::ranges::lower_bound(methods, member.def);
    return after != methods.begin() && at < defs.range[*std::prev(after)].bytes.end;
}

Outcome PythonUses::value(std::uint32_t ref) {
    const auto& refs = in_.facts_.refs;
    const auto context = refs.context[ref];
    if (context != RefContext::type && context != RefContext::inherit) {
        return {};
    }
    const auto name = in_.facts_.str(refs.name[ref]);
    const auto receiver = in_.facts_.str(refs.receiver[ref]);
    const auto enclosing = scope_of(in_.facts_, ref);
    // An annotation is read once the module is there, a base where it stands.
    in_.at_ = context == RefContext::type ? extract::kNone : refs.range[ref].bytes.begin;
    auto o = receiver.empty() ? in_.by_name(name, RefContext::read, enclosing)
                              : in_.member(receiver, false, name, RefContext::read, enclosing, {});
    const auto variable = [&](SymRef target) {
        if (target.def == extract::kNone) {
            return false;
        }
        const auto kind = in_.rec(target.file).surface().defs.kind[target.def];
        return kind == DefKind::variable || kind == DefKind::constant;
    };
    return o.certain() && o.provenance == graph::Provenance::resolved && variable(o.targets.front())
               ? o
               : Outcome{};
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
        if (has == nullptr || has->one()) {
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
        return o; // `json = other()`: whichever `loads` the workspace has says nothing of it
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
    if (first.empty() || first.front() == '?' || in_.held_in_function(first, enclosing)) {
        return true;
    }
    const auto sid = in_.consult(first);
    if (in_.self_.exports.find(sid).empty() && !given_a_value(in_.self_, sid)) {
        return true; // the type is of another scope, or of an `isinstance`
    }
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

bool PythonUses::of_module(Sid name, std::uint32_t row) const {
    const auto& facts = in_.self_.surface();
    return std::ranges::any_of(in_.self_.bound.find(name), [&](std::uint32_t k) {
        return import_of(facts.imports, k) == row && extract::bound_at_top(facts, k);
    });
}

bool PythonUses::plainly_taken(Sid name, std::uint32_t row) {
    const auto& facts = in_.self_.surface();
    const auto spec = facts.str(facts.imports.spec[row]);
    const bool star =
        std::ranges::find(in_.self_.star_exports, row) != in_.self_.star_exports.end();
    const auto item = star ? in_.ws_.strings.str(name) : exported_name(in_.self_, row, name);
    if (in_.self_.imports[row].targets.empty()) {
        return true; // of a module that is not here
    }
    if (item.empty()) {
        return spec.find('.') == std::string_view::npos; // `import a.b as c`: what `a` calls `b`
    }
    const auto from = in_.exporters(row);
    const auto sid = in_.consult(item);
    if (!star) {
        return from.size() == 1 && !bound_again(in_.ws_, from.front(), sid);
    }
    const auto list = in_.consult("__all__");
    return !from.empty() && !item.starts_with('_') && std::ranges::all_of(from, [&](FileId file) {
        return in_.rec(file).language == "python" && only_defined(in_.ws_, file, sid) &&
               in_.rec(file).exports.find(list).empty();
    });
}

std::optional<FileId> PythonUses::module_called(Sid name, std::uint32_t enclosing) {
    std::vector<std::uint32_t> held;
    const auto rows = in_.imports_in_view(name, enclosing, held);
    if (rows.size() != 1) {
        return std::nullopt;
    }
    const auto item = exported_name(in_.self_, rows.front(), name);
    const auto from = in_.exporters(rows.front());
    const auto& modules =
        item.empty() ? from : in_.exported(from, in_.consult(item), extract::kNone).modules;
    return modules.size() == 1 ? std::optional(modules.front()) : std::nullopt;
}

const Workspace::ExportWalk& PythonUses::bound_by(Sid name, std::span<const std::uint32_t> rows) {
    const auto at = in_.self_.surface().imports.range[rows.front()].bytes.begin;
    const auto key = std::tuple{std::vector{in_.file_}, name, at};
    auto known = in_.ws_.export_walks.find(key);
    if (known == in_.ws_.export_walks.end()) {
        auto walk = python_imported(in_.ws_, in_.file_, rows, name);
        known = in_.ws_.export_walks.emplace(key, std::move(walk)).first;
    }
    return in_.asked(known->second);
}

std::uint32_t PythonUses::between(Sid name, std::uint32_t at) const {
    if (at == extract::kNone) {
        return at;
    }
    std::uint32_t above = 0;
    for (const auto& each : top_bindings(in_.self_, name)) {
        above = each.end <= at ? std::max(above, each.end) : above;
    }
    const auto& range = in_.self_.surface().imports.range;
    const auto begin = [](const extract::Range& each) { return each.bytes.begin; };
    auto row = std::ranges::upper_bound(range, at, {}, begin);
    while (row != range.begin()) {
        --row;
        if (row->bytes.end <= at) {
            return std::max(above, row->bytes.end);
        }
    }
    return above;
}

bool PythonUses::told_by_name(Sid name, std::uint32_t enclosing) {
    const auto& self = in_.self_;
    const auto& facts = self.surface();
    std::vector<std::uint32_t> held;
    const auto rows = in_.imports_in_view(name, enclosing, held);
    if (!rows.empty() && !of_module(name, rows.front())) { // a function's own
        return rows.size() == 1 && plainly_taken(name, rows.front());
    }
    if (!self.exports.find(name).empty() || given_a_value(self, name)) {
        return only_defined(in_.ws_, in_.file_, name);
    }
    if (names_a_file(in_.ws_, in_.file_, name)) {
        return false;
    }
    const auto named = self.bound.find(name);
    const auto at_top = [&](std::uint32_t k) { return extract::bound_at_top(facts, k); };
    const auto imports = static_cast<std::size_t>(std::ranges::count_if(named, at_top));
    const auto& stars = self.star_exports;
    if (imports + stars.size() != 1) {
        return imports + stars.size() == 0;
    }
    const auto k = std::ranges::find_if(named, at_top);
    return plainly_taken(name, imports == 0 ? stars.front() : import_of(facts.imports, *k));
}

const Workspace::ExportWalk* PythonUses::bound(Sid name, RefContext context,
                                               std::uint32_t enclosing) {
    return told_by_name(name, enclosing) ? nullptr : &statements(name, context, enclosing);
}

const Workspace::ExportWalk& PythonUses::statements(Sid name, RefContext context,
                                                    std::uint32_t enclosing) {
    std::vector<std::uint32_t> held;
    const auto rows = in_.imports_in_view(name, enclosing, held);
    if (!rows.empty() && !of_module(name, rows.front())) { // a function's own
        return bound_by(name, rows);
    }
    // An annotation is looked up once somebody asks for it, from Python 3.14 on, with
    // `from __future__ import annotations` or in quotes; type checkers read each one so.
    const auto at = context == RefContext::type
                        ? extract::kNone
                        : extract::runs_at(in_.self_.surface(), in_.at_, enclosing);
    return in_.exported(std::array{in_.file_}, name, between(name, at));
}

Outcome PythonUses::as_bound(Outcome o, std::string_view name, RefContext context,
                             std::uint32_t enclosing) {
    const auto& self = in_.self_;
    const auto& facts = self.surface();
    if (std::ranges::any_of(o.targets, [&](SymRef t) { // a function's or a class's
            return t.file == in_.file_ && t.def != extract::kNone &&
                   facts.defs.parent[t.def] != extract::kNone;
        })) {
        return o;
    }
    const auto sid = in_.consult(name);
    const auto* has = bound(sid, context, enclosing);
    if (has == nullptr) {
        // `run = first()`, then `run = second()`: what is called is one of the two.
        const bool named = !self.exports.find(sid).empty() || !self.bound.find(sid).empty() ||
                           !self.star_exports.empty();
        if (context != RefContext::call || o.found() || o.kind == Outcome::Kind::external ||
            !named) {
            return o;
        }
        has = &statements(sid, context, enclosing);
    }
    auto bound = in_.of_walk(*has, context);
    if (context == RefContext::call && !bound.certain()) {
        // `run = wrap(..)`, also below a `def run`
        if (auto value = in_.of_walk(*has, RefContext::read, true); value.found()) {
            bound = std::move(value);
        }
    }
    if (bound.found()) {
        return bound;
    }
    if (o.certain() || has->sure || has->outside()) { // a module, or what a library has
        o = {};
        o.kind = Outcome::Kind::external;
    }
    return o;
}

Outcome PythonUses::as_type(Outcome o, std::string_view name, std::uint32_t enclosing) {
    if (!o.certain() ||
        extract::runs_at(in_.self_.surface(), in_.at_, enclosing) == extract::kNone) {
        return o;
    }
    if (in_.by_name(name, RefContext::inherit, enclosing).targets != o.targets) {
        o.demote();
    }
    return o;
}

const Workspace::ExportWalk& PythonUses::attribute(FileId module, Sid name, std::uint32_t at) {
    // Of another module it is the same wherever at the top this one asks.
    const auto own = module == in_.file_ ? between(name, at) : at == extract::kNone ? at : 0;
    const auto key = std::tuple{std::vector{module, in_.file_}, name, own};
    auto known = in_.ws_.export_walks.find(key);
    if (known == in_.ws_.export_walks.end()) {
        auto walk = python_attribute(in_.ws_, in_.file_, module, name, own);
        known = in_.ws_.export_walks.emplace(key, std::move(walk)).first;
    }
    return in_.asked(known->second);
}

Outcome PythonUses::read(FileId module, std::string_view name, RefContext context,
                         std::uint32_t at) {
    const auto sid = in_.consult(name);
    const bool plain = at == extract::kNone || only_defined(in_.ws_, module, sid);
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
    if (in_.held_in_function(first, enclosing)) { // `def f(till: Till): till.open()`
        return o;
    }
    const auto sid = in_.consult(first);
    const auto* has = bound(sid, context, enclosing);
    if (has == nullptr) { // of a module that has more to say of it, or that has the next of a path
        const auto module = module_called(sid, enclosing);
        const bool found = o.found() || context != RefContext::call; // else one of two variables
        if (!module || (dot == std::string_view::npos && found &&
                        only_defined(in_.ws_, *module, in_.consult(name)))) {
            return o;
        }
        has = &statements(sid, context, enclosing);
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
    if (all.empty()) {
        if (on.outside) { // whichever has the name here
            o = {};
            o.kind = Outcome::Kind::external;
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

std::optional<SymRef> PythonUses::constructor(SymRef cls, std::string_view keyword) {
    constexpr std::string_view init = "__init__";
    in_.consult(init);
    const auto found = in_.find_member(cls, init, RefContext::call, 0);
    if (!found || found->size() != 1) {
        return std::nullopt;
    }
    const auto made = found->front();
    const SymRef owner{made.file, in_.rec(made.file).surface().defs.parent[made.def]};
    const auto& classes = in_.python_super().classes(cls);
    const auto here = [](SymRef each) { return each.def != extract::kNone; };
    const bool outside = !std::ranges::all_of(classes, here);
    bool below = true; // of the class that has the `__init__`
    bool decorated = false;
    for (const auto each : classes) {
        below = below && each != owner;
        if (!here(each)) {
            continue;
        }
        const auto modifiers = in_.rec(each.file).surface().defs.modifiers[each.def];
        decorated = decorated || (below && (modifiers & extract::modifier::given) != 0);
        if ((decorated || (outside && below)) &&
            declared(in_.direct_members(each, keyword, RefContext::write, false))) {
            return std::nullopt;
        }
    }
    return below ? std::nullopt : std::optional(made);
}

} // namespace ulsp::analysis::resolve
