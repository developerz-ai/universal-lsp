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
    if (in_.imports_in_view(bound, enclosing, held).empty()) {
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
    return either.found() ? either : o; // more than are listed: the import's alone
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

std::optional<FileId> PythonUses::module_called(Sid name) {
    const auto& im = in_.self_.surface().imports;
    const auto named = in_.self_.bound.find(name);
    const auto k = std::ranges::find_if(named, [&](std::uint32_t each) {
        return extract::bound_at_top(in_.self_.surface(), each);
    });
    if (k == named.end()) {
        return std::nullopt;
    }
    const auto row = import_of(im, *k);
    const auto item = exported_name(in_.self_, row, name);
    const auto from = in_.exporters(row);
    const auto& modules =
        item.empty() ? from : in_.exported(from, in_.consult(item), extract::kNone).modules;
    return modules.size() == 1 ? std::optional(modules.front()) : std::nullopt;
}

const Workspace::ExportWalk* PythonUses::bound_by(Sid name, std::span<const std::uint32_t> rows) {
    const auto at = in_.self_.surface().imports.range[rows.front()].bytes.begin;
    const auto key = std::tuple{std::vector{in_.file_}, name, at};
    auto known = in_.ws_.export_walks.find(key);
    if (known == in_.ws_.export_walks.end()) {
        auto walk = python_imported(in_.ws_, in_.file_, rows, name);
        known = in_.ws_.export_walks.emplace(key, std::move(walk)).first;
    }
    return &in_.asked(known->second);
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

const Workspace::ExportWalk* PythonUses::bound(Sid name, RefContext context,
                                               std::uint32_t enclosing) {
    const auto& self = in_.self_;
    const auto& facts = self.surface();
    const auto& im = facts.imports;
    std::vector<std::uint32_t> held;
    const auto rows = in_.imports_in_view(name, enclosing, held);
    const auto named = self.bound.find(name);
    const auto of_module = [&](std::uint32_t k) { return extract::bound_at_top(facts, k); };
    if (!rows.empty() && std::ranges::none_of(named, [&](std::uint32_t k) {
            return import_of(im, k) == rows.front() && of_module(k);
        })) { // a function's own
        return rows.size() == 1 && plainly_taken(name, rows.front()) ? nullptr
                                                                     : bound_by(name, rows);
    }
    const auto imports = static_cast<std::size_t>(std::ranges::count_if(named, of_module));
    const auto& stars = self.star_exports;
    if (!self.exports.find(name).empty() || given_a_value(self, name)) {
        if (only_defined(in_.ws_, in_.file_, name)) {
            return nullptr;
        }
    } else if (!names_a_file(in_.ws_, in_.file_, name)) {
        const auto k = std::ranges::find_if(named, of_module);
        if (imports + stars.size() == 0 ||
            (imports + stars.size() == 1 &&
             plainly_taken(name, imports == 0 ? stars.front() : import_of(im, *k)))) {
            return nullptr;
        }
    }
    // An annotation is looked up once somebody asks for it, from Python 3.14 on, with
    // `from __future__ import annotations` or in quotes; type checkers read each one so.
    const auto at =
        context == RefContext::type ? extract::kNone : extract::runs_at(facts, in_.at_, enclosing);
    return &in_.exported(std::array{in_.file_}, name, between(name, at));
}

Outcome PythonUses::as_bound(Outcome o, std::string_view name, RefContext context,
                             std::uint32_t enclosing) {
    const auto& facts = in_.self_.surface();
    if (std::ranges::any_of(o.targets, [&](SymRef t) { // a function's or a class's
            return t.file == in_.file_ && t.def != extract::kNone &&
                   facts.defs.parent[t.def] != extract::kNone;
        })) {
        return o;
    }
    const auto* has = bound(in_.consult(name), context, enclosing);
    if (has == nullptr) {
        return o;
    }
    auto bound = in_.of_walk(*has, context);
    if (!bound.found() && context == RefContext::call) {
        bound = in_.of_walk(*has, RefContext::read); // `run = wrap(..)`
    }
    if (bound.found()) {
        return bound;
    }
    if (o.certain() || has->sure) { // a module, or what one that is not here has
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
    const auto as = [&](RefContext asked) {
        return plain ? in_.in_exports(std::span(&module, 1), name, asked)
                     : in_.of_walk(attribute(module, sid, at), asked);
    };
    auto o = as(context);
    return o.kind == Outcome::Kind::none && context == RefContext::call
               ? as(RefContext::read) // `run = wrap(..)`
               : o;
}

std::vector<FileId> PythonUses::modules_at(const Workspace::ExportWalk& first,
                                           std::string_view path, std::uint32_t at) {
    if (!first.one_module()) {
        return {};
    }
    auto files = first.modules;
    for (auto dot = path.find('.'); dot != std::string_view::npos;) {
        const auto next = path.find('.', dot + 1);
        if (files.empty()) { // a folder, which has no name of its own
            files = python_module(in_.ws_, in_.file_, path.substr(0, next));
        } else {
            const auto name =
                path.substr(dot + 1, next == std::string_view::npos ? next : next - dot - 1);
            const auto& step = attribute(files.front(), in_.consult(name), at);
            files = step.one_module() ? step.modules : std::vector<FileId>{};
            if (files.empty()) {
                return files;
            }
        }
        dot = next;
    }
    return files;
}

Outcome PythonUses::member(Outcome o, std::string_view receiver, std::string_view name,
                           RefContext context, std::uint32_t enclosing) {
    const auto dot = receiver.find('.');
    const auto first = receiver.substr(0, dot);
    if (in_.held_in_function(first, enclosing)) { // `def f(till: Till): till.open()`
        return o;
    }
    const auto& facts = in_.self_.surface();
    const auto sid = in_.consult(first);
    const auto at =
        context == RefContext::type ? extract::kNone : extract::runs_at(facts, in_.at_, enclosing);
    const auto* has = bound(sid, context, enclosing);
    if (has == nullptr && at != extract::kNone) { // of a module that may be read to its half
        if (const auto module = module_called(sid);
            module && !only_defined(in_.ws_, *module, in_.consult(name))) {
            has = &in_.exported(std::array{in_.file_}, sid, between(sid, at));
        }
    }
    if (has == nullptr) {
        return o;
    }
    if (dot != std::string_view::npos) { // `o`: by an `import shop.tills`
        if (!o.found()) {
            return o;
        }
        const auto files = modules_at(*has, receiver, at);
        auto its = files.empty() ? Outcome{} : read(files.front(), name, context, at);
        if (its.found()) {
            return its;
        }
        o.demote();
        return o;
    }
    std::vector<SymRef> all;
    bool sure = has->one();
    const auto take = [&](const Outcome& its) {
        std::ranges::copy_if(its.targets, std::back_inserter(all),
                             [&](SymRef t) { return std::ranges::find(all, t) == all.end(); });
        sure = sure && (!its.found() || its.certain());
    };
    for (const auto def : has->defs) {
        if (extract::names_type(in_.rec(def.file).surface().defs.kind[def.def])) {
            take(Outcome::of(in_.called_on(def, name, context), graph::Provenance::resolved));
        } else {
            const auto value = Outcome::of({def}, graph::Provenance::resolved);
            take(in_.held_member(value, name, context));
        }
    }
    for (const auto module : has->modules) {
        take(read(module, name, context, at));
    }
    if (all.empty()) {
        if (o.found()) {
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
                         std::uint32_t enclosing) {
    if (!o.found()) {
        return o;
    }
    const auto* has = bound(in_.consult(receiver), context, enclosing);
    if (has == nullptr) {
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
