// What a value has in Python whose type is written between two statements that bind the name of it:
// `def go(till: Till)` below an import of `Till` and above a `class Till`. Before 3.14 Python looks
// the annotation up where it stands, from there on once somebody asks, so it is either class.
#include "analysis/resolve/types.hpp"
#include "lookup.hpp"
#include "python_name.hpp"
#include "python_scopes.hpp"
#include "python_uses.hpp"
#include "quoted_programs.hpp"
#include "records.hpp"

#include <algorithm>
#include <iterator>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::RefContext;

std::uint32_t PythonUses::in_arm(Sid name, std::uint32_t enclosing) const {
    if (!python_name(in_.ws_, in_.file_, name).in_arms) {
        return extract::kNone;
    }
    const auto& defs = in_.self_.surface().defs;
    auto at = in_.place(enclosing);
    for (auto def = enclosing; def != extract::kNone; def = defs.parent[def]) {
        at = defs.range[def].bytes.begin; // one place for all of a function
    }
    return at == extract::kNone ? at : python_arms(in_.ws_, in_.file_).from(at);
}

std::optional<Outcome> PythonUses::above_its_class(std::uint32_t ref, extract::Annotation read) {
    const auto& refs = in_.facts_.refs;
    const auto name = in_.ws_.strings.find(in_.facts_.str(refs.name[ref]));
    const auto at = refs.range[ref].bytes.begin;
    const auto enclosing = scope_of(in_.facts_, ref);
    const auto cls = refs.receiver[ref].length == 0 && name
                         ? extract::class_seen_from(in_.facts_, at, enclosing)
                         : extract::kNone;
    const auto& defs = in_.self_.surface().defs;
    if (cls == extract::kNone ||
        std::ranges::none_of(in_.self_.by_name.find(*name), [&](std::uint32_t d) {
            return defs.parent[d] == cls && extract::names_type(defs.kind[d]) &&
                   python_unbound_yet(in_.self_, d, at, RefContext::inherit);
        })) {
        return std::nullopt;
    }
    in_.at_ = at;
    const auto spelled = in_.ws_.strings.str(*name);
    auto late = in_.by_name(spelled, RefContext::type, enclosing);
    const auto there = in_.by_name(spelled, RefContext::inherit, enclosing);
    // Before 3.14 an error, if nothing has it there.
    const bool bound =
        there.found() || !statements(*name, RefContext::inherit, enclosing).nothing();
    if (read == extract::Annotation::late || !bound) {
        return late;
    }
    late.targets.insert(late.targets.end(), there.targets.begin(), there.targets.end());
    auto either = Outcome::of(std::move(late.targets), graph::Provenance::resolved);
    either.demote();
    return either;
}

std::optional<Outcome> PythonUses::of_either_type(const TypeIn& in, std::string_view name,
                                                  RefContext context) {
    const auto cut = in.type.rfind('.');
    const bool bare = cut == std::string_view::npos;
    const auto first = in_.ws_.strings.find(in.type.substr(0, in.type.find('.')));
    if (!first) {
        return std::nullopt;
    }
    const auto& its = python_name(in_.ws_, in_.file_, *first);
    if (its.between.empty()) {
        return std::nullopt; // one that comes there has a line for the name (bound_lines)
    }
    in_.consulted_.insert(python_binding(in_.ws_, in_.file_, *first)); // which two it is between
    std::vector<std::uint32_t> held;
    if (const auto rows = in_.imports_in_view(*first, in.enclosing, held);
        !rows.empty() && !of_module(*first, rows.front())) {
        return std::nullopt; // a function's own, which an annotation in it means
    }
    const auto here = std::exchange(in_.at_, in.at);
    const auto late = in_.types_named(in.type, in.enclosing);
    const auto& defs = in_.self_.surface().defs;
    const bool own = std::ranges::any_of(late.targets, [&](SymRef t) {
        return bare && t.file == in_.file_ && defs.parent[t.def] != extract::kNone;
    });
    std::vector<SymRef> all;
    bool told = late.certain();
    bool apart = false;
    const auto take = [&](const Outcome& types) {
        for (const auto type : types.targets) {
            const auto members = in_.member_of(type, name, context, 0);
            told = told && !members.empty();
            std::ranges::copy_if(members, std::back_inserter(all), [&](SymRef member) {
                return std::ranges::find(all, member) == all.end();
            });
        }
    };
    const auto& arms = python_arms(in_.ws_, in_.file_);
    const auto from = in_.place(in.enclosing);
    for (const auto place : its.between) {
        if (own) {
            break;
        }
        if (arms.apart(from, place)) {
            continue; // what stands there runs in no program that this does
        }
        in_.at_ = place;
        if (statements(*first, RefContext::inherit, extract::kNone).nothing()) {
            continue; // before 3.14 no program, and from then on the last
        }
        const auto early = bare ? in_.by_name(in.type, RefContext::inherit, extract::kNone)
                                : member({}, in.type.substr(0, cut), in.type.substr(cut + 1),
                                         RefContext::inherit, extract::kNone);
        if (early.kind == late.kind && early.targets == late.targets) {
            continue;
        }
        told = told && early.certain();
        take(early);
        apart = true;
    }
    if (apart) {
        take(late);
    }
    in_.at_ = here;
    if (all.empty()) {
        return std::nullopt; // none of the two is known to have it
    }
    auto o = Outcome::of(std::move(all), graph::Provenance::resolved);
    if (!told) {
        o.demote();
    } else {
        o.closed = !o.certain();
    }
    return o;
}

std::optional<TypeIn> PythonUses::given_by(SymRef callee, const TypeIn* object) {
    const auto type = in_.type_of(callee, object);
    const auto& there = in_.rec(callee.file);
    if (!type || callee.def == extract::kNone || there.language != "python" ||
        !extract::holds_value(there.surface().defs.kind[callee.def])) {
        return type;
    }
    return type->itself ? in_.step(*type, "__new__()~.") : std::nullopt; // Solver::made_elsewhere
}

std::optional<ReadOf> PythonUses::read_of(SymRef member, const TypeIn& object) {
    const auto& there = in_.rec(member.file);
    const auto declares = there.surface().defs.parent[member.def];
    if (declares == extract::kNone) {
        return std::nullopt;
    }
    Lookup at(in_.ws_, object.file, in_.rec(object.file).surface(), in_.consulted_, in_.stems_);
    auto proven = graph::Provenance::resolved;
    const auto cls = at.type_in(object, proven);
    if (!cls || proven != graph::Provenance::resolved) {
        return std::nullopt;
    }
    return ReadOf{.declares = there.def_name[declares],
                  .reads = in_.rec(cls->file).def_name[cls->def]};
}

} // namespace ulsp::analysis::resolve
