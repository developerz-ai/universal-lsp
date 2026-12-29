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
    in_.at_ = refs.range[ref].bytes.begin;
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

const Workspace::ExportWalk* PythonUses::bound_again(Sid name, std::uint32_t at,
                                                     std::uint32_t enclosing) {
    std::vector<std::uint32_t> held;
    if (bound_once(in_.self_, name) ||
        std::ranges::any_of(in_.imports_in_view(name, enclosing, held), [&](std::uint32_t i) {
            return !in_.self_.surface().imports.visible[i].empty(); // a function's own
        })) {
        return nullptr;
    }
    if (at != extract::kNone) { // code between the same two statements finds the same
        const auto all = top_bindings(in_.self_, name);
        const auto below = std::ranges::upper_bound(all, at, {}, &extract::TopBinding::end);
        at = below == all.begin() ? 0 : std::prev(below)->end;
    }
    return &in_.exported(std::array{in_.file_}, name, at);
}

Outcome PythonUses::as_bound(Outcome o, std::string_view name, RefContext context,
                             std::uint32_t enclosing) {
    const auto& facts = in_.self_.surface();
    const auto of_a_scope = [&](SymRef t) { // a function's or a class's
        return t.file == in_.file_ && t.def != extract::kNone &&
               facts.defs.parent[t.def] != extract::kNone;
    };
    if ((!o.found() && o.kind != Outcome::Kind::external) ||
        std::ranges::any_of(o.targets, of_a_scope)) {
        return o;
    }
    const auto sid = in_.consult(name);
    const auto at = extract::runs_at(facts, in_.at_, enclosing);
    const auto* has = bound_again(sid, at, enclosing);
    if (has == nullptr) {
        return o;
    }
    auto bound = in_.of_walk(*has, context);
    if (!bound.found() && context == RefContext::call) {
        bound = in_.of_walk(*has, RefContext::read); // `run = wrap(..)`
    }
    if (context == RefContext::type && at != extract::kNone) {
        // Python reads an annotation where it stands, or once somebody asks for it.
        const auto later = in_.of_walk(*bound_again(sid, extract::kNone, enclosing), context);
        if (later.targets != bound.targets || later.certain() != bound.certain()) {
            std::ranges::copy_if(later.targets, std::back_inserter(bound.targets), [&](SymRef t) {
                return std::ranges::find(bound.targets, t) == bound.targets.end();
            });
            bound = Outcome::of(std::move(bound.targets), graph::Provenance::heuristic);
            bound.demote();
        }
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

Outcome PythonUses::held(Outcome o, std::string_view receiver, std::uint32_t enclosing) {
    if (!o.found()) {
        return o;
    }
    auto name = in_.consult(receiver); // `import shop.tills` has the whole of it
    if (in_.self_.bound.find(name).empty()) {
        name = in_.consult(receiver.substr(0, receiver.find('.')));
    }
    const auto at = extract::runs_at(in_.self_.surface(), in_.at_, enclosing);
    const auto* has = bound_again(name, at, enclosing);
    if (has == nullptr || (has->empty() && !has->guessed)) {
        return o; // nothing here binds it, or one statement
    }
    const auto here = [&](SymRef t) { return t.file == in_.file_; };
    const bool own = std::ranges::any_of(has->defs, here);
    std::vector<FileId> imported = has->modules;
    for (const auto def : has->defs) {
        if (!here(def) && std::ranges::find(imported, def.file) == imported.end()) {
            imported.push_back(def.file);
        }
    }
    // An import and a value of the file's own: what the value is says more (or_assigned).
    const bool one =
        std::ranges::any_of(o.targets, here) ? own && imported.empty() : imported.size() == 1;
    if (has->guessed || !one) {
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
