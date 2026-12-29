#include "python_uses.hpp"

#include "lookup.hpp"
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

Outcome PythonUses::or_starred(Outcome o, std::string_view name, RefContext context,
                               std::uint32_t enclosing) {
    if (!o.certain() || o.targets.front().def == extract::kNone) {
        return o;
    }
    const auto target = o.targets.front();
    const auto& facts = in_.self_.surface();
    const auto sid = in_.consult(name);
    const auto stars = stars_over(in_.self_, sid, name);
    const bool at_top = target.file != in_.file_ || facts.defs.parent[target.def] == extract::kNone;
    std::vector<std::uint32_t> held;
    if (stars.empty() || !at_top ||
        std::ranges::any_of(in_.imports_in_view(sid, enclosing, held), [&](std::uint32_t i) {
            return !facts.imports.visible[i].empty(); // a function's own
        })) {
        return o;
    }
    // What stands above it at the top of the file runs before it, a class's body too.
    auto around = enclosing;
    while (around != extract::kNone && extract::names_type(facts.defs.kind[around])) {
        around = facts.defs.parent[around];
    }
    if (around == extract::kNone && in_.at_ < facts.imports.range[stars.front()].bytes.begin) {
        return o;
    }
    const auto kind = in_.rec(target.file).surface().defs.kind[target.def];
    auto all = in_.in_exports(std::array{in_.file_}, name,
                              accepts(context, kind) ? context : RefContext::read);
    return all.found() ? all : o;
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
