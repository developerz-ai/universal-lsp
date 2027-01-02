#include "python_uses.hpp"

#include "lookup.hpp"
#include "python_exports.hpp"
#include "python_name.hpp"
#include "python_super.hpp"
#include "quoted_programs.hpp"
#include "records.hpp"

#include <algorithm>
#include <array>
#include <iterator>
#include <optional>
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
    const auto& body = python_class_body(in_.ws_, {member.file, cls});
    return assigned_in(defs, body.method_before(member.def), member.def);
}

Outcome PythonUses::value(std::uint32_t ref) {
    const auto& refs = in_.facts_.refs;
    const auto context = refs.context[ref];
    if (context != RefContext::type && context != RefContext::inherit) {
        return {};
    }
    const auto name = in_.facts_.str(refs.name[ref]);
    const auto receiver = in_.facts_.str(refs.receiver[ref]);
    auto enclosing = scope_of(in_.facts_, ref);
    const auto& defs = in_.facts_.defs;
    const auto begin = refs.range[ref].bytes.begin;
    const auto cls = extract::read_in(in_.facts_, begin, enclosing);
    if (context == RefContext::type && receiver.empty() && cls != extract::kNone &&
        extract::names_type(defs.kind[cls])) {
        // `def turn(self) -> Size` below `Size = int` in the class; above it, the module's.
        for (const auto d : in_.self_.by_name.find(in_.consult(name))) {
            if (defs.parent[d] == cls && extract::holds_value(defs.kind[d]) &&
                defs.range[d].bytes.end <= begin) {
                return Outcome::of({{in_.file_, d}}, graph::Provenance::resolved);
            }
        }
        enclosing = defs.parent[cls];
    }
    // An annotation is read once the module is there, a base where it stands.
    in_.at_ = context == RefContext::type ? extract::kNone : begin;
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

Outcome PythonUses::annotated(Outcome o, std::uint32_t ref) {
    const auto& refs = in_.facts_.refs;
    const auto read = extract::annotation(in_.facts_, ref, in_.ws_.files.path(in_.file_));
    if (read == extract::Annotation::none) {
        return o;
    }
    const bool type = refs.context[ref] == RefContext::type;
    if (auto either = above_its_class(ref, read)) {
        return *std::move(either);
    }
    const auto name = in_.facts_.str(refs.name[ref]);
    const auto receiver = in_.facts_.str(refs.receiver[ref]);
    const bool bare = receiver.empty();
    const auto first = in_.ws_.strings.intern(bare ? name : receiver.substr(0, receiver.find('.')));
    const auto& its = python_name(in_.ws_, in_.file_, first);
    const auto& defs = in_.self_.surface().defs;
    const auto enclosing = scope_of(in_.facts_, ref);
    in_.at_ = refs.range[ref].bytes.begin;
    if (!its.again || its.crowded || o.kind == Outcome::Kind::over_cap ||
        extract::runs_at(in_.self_.surface(), in_.at_, enclosing) == extract::kNone ||
        (bare && std::ranges::any_of(o.targets, [&](SymRef t) { // of a class around it
             return t.file == in_.file_ && t.def != extract::kNone &&
                    defs.parent[t.def] != extract::kNone;
         }))) {
        return o;
    }
    const auto& there = statements(first, RefContext::inherit, enclosing);
    const auto& late = statements(first, RefContext::type, enclosing);
    const bool same = there.modules == late.modules && there.folders == late.folders;
    if (there.defs == late.defs && there.guessed == late.guessed &&
        (bare || same)) { // a module alone is no type
        return o;
    }
    Outcome other;
    if (bare) {
        other = in_.of_walk(type ? there : late, refs.context[ref]);
    } else {
        in_.at_ = extract::kNone;
        other = member({}, receiver, name, refs.context[ref], enclosing);
    }
    if (!other.found()) {
        other.kind = Outcome::Kind::external;
    }
    if (there.nothing() || read == extract::Annotation::late) {
        return type ? o : other;
    }
    if (o.certain() && other.targets == o.targets) { // `m.Till` of a module that hands on a's
        return other;
    }
    other.targets.insert(other.targets.end(), o.targets.begin(), o.targets.end());
    auto either = Outcome::of(std::move(other.targets), graph::Provenance::resolved);
    either.demote();
    return either.found() ? either : o;
}

bool PythonUses::of_module(Sid name, std::uint32_t row) const {
    const auto& facts = in_.self_.surface();
    const auto places = in_.self_.bound.find(name);
    const auto first = facts.imports.first_bound[row];
    const auto end = first + facts.imports.bound_count[row];
    return std::any_of(std::ranges::lower_bound(places, first),
                       std::ranges::lower_bound(places, end),
                       [&](std::uint32_t k) { return extract::bound_at_top(facts, k); });
}

const Workspace::ExportWalk& PythonUses::untold() {
    static const auto kAny = [] {
        Workspace::ExportWalk any;
        any.guessed = any.valued = true;
        return any;
    }();
    return kAny;
}

const PythonName& PythonUses::watched(FileId module, Sid name) {
    const auto& its = python_name(in_.ws_, module, name);
    if (its.of_package) {
        in_.consulted_.insert(python_binding(in_.ws_, module, name));
    }
    return its;
}

PythonName::Found& PythonUses::found(PythonName& its) const {
    if (its.found.turn != in_.ws_.turn) {
        its.found = {};
        its.found.turn = in_.ws_.turn;
    }
    return its.found;
}

bool PythonUses::defines(FileId module, Sid name) {
    return watched(module, name).only_defined;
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
    if (in_.self_.imports[row].perhaps) {
        return false;
    }
    if (item.empty()) {
        return spec.find('.') == std::string_view::npos; // `import a.b as c`: what `a` calls `b`
    }
    const auto from = in_.exporters(row);
    const auto sid = in_.consult(item);
    if (!star) {
        return from.size() == 1 && !watched(from.front(), sid).again;
    }
    const auto list = in_.ws_.strings.intern("__all__");
    if (from.empty() || item.starts_with('_')) {
        return false;
    }
    bool every = true;
    for (const auto file : from) { // each is asked, or the files decide which are waited for
        in_.consulted_.insert(python_binding(in_.ws_, file, list));
        every = in_.rec(file).language == "python" && defines(file, sid) &&
                in_.rec(file).exports.find(list).empty() && every;
    }
    return every;
}

std::optional<FileId> PythonUses::module_called(Sid name, std::uint32_t enclosing) {
    auto& its = python_name(in_.ws_, in_.file_, name);
    if (!its.imported) {
        return std::nullopt;
    }
    const auto called = [&]() -> std::optional<FileId> {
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
    };
    if (its.inside) {
        return called();
    }
    if (const auto& known = found(its).called) {
        return *known;
    }
    const auto module = called();
    found(its).called.emplace(module);
    return module;
}

const Workspace::ExportWalk& PythonUses::bound_by(Sid name, std::span<const std::uint32_t> rows) {
    const auto at = in_.self_.surface().imports.range[rows.front()].bytes.begin;
    const std::array files{in_.file_};
    const WalkAsked key{.files = files, .name = name, .at = at};
    auto known = in_.ws_.export_walks.find(key);
    if (known == in_.ws_.export_walks.end()) {
        auto walk = python_imported(in_.ws_, in_.file_, rows, name);
        known = in_.ws_.export_walks.emplace(WalkKey(key), std::move(walk)).first;
    }
    return in_.asked(known->second);
}

std::uint32_t PythonUses::between(Sid name, std::uint32_t at) const {
    if (at == extract::kNone) {
        return at;
    }
    const auto& all = python_name(in_.ws_, in_.file_, name).all; // in their order
    const auto below = std::ranges::upper_bound(all, at, {}, &extract::TopBinding::end);
    const auto above = below == all.begin() ? 0U : std::prev(below)->end;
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
    auto& its = python_name(in_.ws_, in_.file_, name);
    const bool given = its.defined || its.given;
    if (its.inside) {
        std::vector<std::uint32_t> held;
        const auto rows = in_.imports_in_view(name, enclosing, held);
        if (!rows.empty() && !of_module(name, rows.front())) { // a function's own
            return !given && rows.size() == 1 && plainly_taken(name, rows.front());
        }
    }
    if (const auto known = found(its).told) {
        return *known;
    }
    const auto by_imports = [&] { // which alone bind it
        return its.all.size() == 1 ? plainly_taken(name, its.all.front().row) : its.all.empty();
    };
    const bool told = given ? its.only_defined : !its.a_file && by_imports();
    found(its).told = told;
    return told;
}

const Workspace::ExportWalk* PythonUses::bound(Sid name, RefContext context,
                                               std::uint32_t enclosing) {
    return told_by_name(name, enclosing) && in_arm(name, enclosing) == extract::kNone
               ? nullptr
               : &statements(name, context, enclosing);
}

const Workspace::ExportWalk& PythonUses::statements(Sid name, RefContext context,
                                                    std::uint32_t enclosing) {
    const auto& its = python_name(in_.ws_, in_.file_, name);
    if (its.inside) {
        std::vector<std::uint32_t> held;
        const auto rows = in_.imports_in_view(name, enclosing, held);
        if (!rows.empty() && !of_module(name, rows.front())) { // a function's own
            return bound_by(name, rows);
        }
    }
    if (its.crowded) {
        return untold();
    }
    // An annotation is looked up once somebody asks for it, from Python 3.14 on, with
    // `from __future__ import annotations` or in quotes. Before that where it stands: annotated().
    const auto at = context == RefContext::type
                        ? extract::kNone
                        : extract::runs_at(in_.self_.surface(), in_.at_, enclosing);
    const std::array files{in_.file_};
    const WalkAsked key{
        .files = files, .name = name, .at = between(name, at), .from = in_arm(name, enclosing)};
    auto known = in_.ws_.export_walks.find(key);
    if (known == in_.ws_.export_walks.end()) {
        auto walk = python_exports(in_.ws_, files, name, key.at, key.from);
        known = in_.ws_.export_walks.emplace(WalkKey(key), std::move(walk)).first;
    }
    return in_.asked(known->second);
}

bool PythonUses::of_library(Sid name, std::uint32_t enclosing) {
    std::vector<std::uint32_t> held;
    return python_name(in_.ws_, in_.file_, name).imported &&
           !in_.imports_in_view(name, enclosing, held).empty() &&
           statements(name, RefContext::type, enclosing).outside();
}

Outcome PythonUses::or_imported(Outcome o, std::uint32_t def, Sid name, RefContext context,
                                std::uint32_t enclosing) {
    std::vector<std::uint32_t> held;
    const auto rows = in_.imports_in_view(name, enclosing, held);
    if (rows.empty() || of_module(name, rows.front())) {
        return o;
    }
    const auto& facts = in_.self_.surface();
    const auto within = facts.defs.parent[def];
    const auto by = extract::definition_at(facts, facts.imports.range[rows.front()].bytes.begin);
    auto at = by; // the function that imports it, and those around that
    while (at != within && at != extract::kNone) {
        at = facts.defs.parent[at];
    }
    if (at != within) {
        return o; // which is further out
    }
    const auto& has = bound_by(name, rows);
    auto imported = in_.of_walk(has, context);
    if (by != within) { // and is further in
        if (!imported.found()) {
            imported.kind = Outcome::Kind::external;
        }
        return imported;
    }
    o.targets.insert(o.targets.end(), imported.targets.begin(), imported.targets.end());
    auto either = Outcome::of(std::move(o.targets), graph::Provenance::resolved);
    either.demote(); // `except ImportError: def run(): ..`
    return either;
}

Outcome PythonUses::or_outside(Outcome o, std::uint32_t def, std::string_view name,
                               RefContext context) {
    const auto& defs = in_.self_.surface().defs;
    const auto cls = defs.parent[def];
    if (!o.found() || !extract::names_type(defs.kind[cls]) ||
        defs.range[def].start_col <= python_class_body(in_.ws_, {in_.file_, cls}).column) {
        return o;
    }
    auto around = defs.parent[cls]; // no class further out is seen from the body of this one
    while (around != extract::kNone && extract::names_type(defs.kind[around])) {
        around = defs.parent[around];
    }
    const auto outside = in_.by_name(name, context, around);
    if (!outside.found() && outside.kind != Outcome::Kind::external) {
        return o;
    }
    o.targets.insert(o.targets.end(), outside.targets.begin(), outside.targets.end());
    o = Outcome::of(std::move(o.targets), graph::Provenance::resolved);
    o.demote();
    return o;
}

Outcome PythonUses::as_bound(Outcome o, std::string_view name, RefContext context,
                             std::uint32_t enclosing) {
    const auto& self = in_.self_;
    const auto& facts = self.surface();
    const auto own = std::ranges::find_if(o.targets, [&](SymRef t) { // a function's or a class's
        return t.file == in_.file_ && t.def != extract::kNone &&
               facts.defs.parent[t.def] != extract::kNone;
    });
    const auto sid = in_.consult(name);
    if (own != o.targets.end()) {
        const auto def = own->def;
        return or_outside(or_imported(std::move(o), def, sid, context, enclosing), def, name,
                          context);
    }
    const auto* has = bound(sid, context, enclosing);
    if (has == &untold()) {
        o.demote();
        return o;
    }
    if (has == nullptr) {
        // `run = first()`, then `run = second()`: what is called is one of the two.
        if (context != RefContext::call || o.found() || o.kind == Outcome::Kind::external ||
            o.kind == Outcome::Kind::over_cap) {
            return o;
        }
        const auto& its = python_name(in_.ws_, in_.file_, sid);
        if (!its.defined && !its.imported && self.star_exports.empty()) {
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
    if (bound.found() || bound.kind == Outcome::Kind::over_cap) {
        return bound;
    }
    if (o.certain() || has->sure || has->outside()) { // a module, or what a library has
        o = {};
        o.kind = Outcome::Kind::external;
    }
    return o;
}

Outcome PythonUses::type_called(std::string_view name, std::uint32_t enclosing) {
    auto& its = python_name(in_.ws_, in_.file_, in_.ws_.strings.intern(name));
    // An import of a function is seen from there on alone, and a program in a string has names of
    // its own. Else a type means the same in all of `enclosing`, but for the arms of the module:
    // nothing here asks where in it.
    if (its.inside || in_.facts_.quoted_at(in_.at_) != extract::kNone ||
        (its.in_arms && enclosing == extract::kNone)) {
        return as_type(in_.by_name(name, RefContext::type, enclosing), name, enclosing);
    }
    if (const auto& [in, known] = found(its).type; known != nullptr && in == enclosing) {
        return as_type(*known, name, enclosing);
    }
    auto o = in_.by_name(name, RefContext::type, enclosing);
    found(its).type = {enclosing, std::make_shared<const Outcome>(o)};
    return as_type(std::move(o), name, enclosing);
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
