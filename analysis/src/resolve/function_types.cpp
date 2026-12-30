#include "function_types.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "closed_sets.hpp"
#include "kotlin_lookup.hpp"
#include "lookup.hpp"
#include "overloads.hpp"
#include "wrappers.hpp"

#include <algorithm>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using graph::Provenance;

namespace {

/// Where what `in` hands on is written.
TypeIn::Place place_of_argument(const TypeIn& in) {
    return in.argument_in.value_or(
        TypeIn::Place{.file = in.file, .enclosing = in.enclosing, .at = in.at});
}

/// `in` read in definition `def`, which is given what `in` hands on.
TypeIn inside(SymRef def, const TypeIn& in) {
    TypeIn where{.type = {}, .file = def.file, .enclosing = def.def};
    where.given = in.argument;
    where.given_in = place_of_argument(in);
    return where;
}

} // namespace

std::optional<SymRef> FunctionTypes::definition(const TypeIn& type) {
    const auto& facts = in_.rec(type.file).surface();
    Lookup there(in_.ws_, type.file, facts, in_.consulted_, in_.stems_);
    there.at_ = type.at;
    auto proven = Provenance::resolved;
    if (const auto one = there.type_in(type, proven)) {
        return proven == Provenance::resolved && one->def != extract::kNone ? one : std::nullopt;
    }
    // `interface Event<T> { }` beside `namespace Event { }`: no value has the type of that.
    auto named = there.types_named(type.type, type.enclosing);
    if (named.in_doubt || named.alone != Provenance::resolved) {
        return std::nullopt;
    }
    std::erase_if(named.targets, [&](SymRef t) {
        return in_.rec(t.file).surface().defs.kind[t.def] == DefKind::module;
    });
    return named.targets.size() == 1 ? std::optional(named.targets.front()) : std::nullopt;
}

std::optional<TypeIn> FunctionTypes::same(TypeIn a, const TypeIn& b) {
    if (a.itself != b.itself) {
        return std::nullopt;
    }
    const auto parent = [&](const TypeIn& in) {
        return in.enclosing == extract::kNone
                   ? in.enclosing
                   : in_.rec(in.file).surface().defs.parent[in.enclosing];
    };
    const bool spelled = a.file == b.file && a.type == b.type && parent(a) == parent(b);
    // A type written in place is counted from the definition that says it.
    const auto in_place = [](std::string_view hint) {
        return hint.find(extract::kInPlace) != std::string_view::npos;
    };
    const auto given_by = [](const TypeIn& in) {
        return in.given_in ? in.given_in->enclosing : in.enclosing;
    };
    if (((in_place(a.type) || in_place(a.argument)) && a.enclosing != b.enclosing) ||
        (in_place(a.given) && given_by(a) != given_by(b))) {
        return std::nullopt;
    }
    const bool holds = a.argument == b.argument && a.given == b.given && a.library == b.library;
    if (spelled && holds) {
        return a;
    }
    if (a.type == extract::kFunctionType || a.type == extract::kOneOf || in_place(a.type) ||
        in_place(b.type)) {
        return std::nullopt;
    }
    if (!spelled) {
        const auto one = definition(a);
        if (!one || one != definition(b)) {
            return std::nullopt;
        }
    }
    a.argument = {}; // a `Box` both, of what is not told
    a.argument_in.reset();
    return a;
}

FunctionTypes::Said FunctionTypes::both(Said a, const Said& b) {
    if (!a.told || !b.told) {
        return {};
    }
    if (a.type && b.type) {
        a.type = same(*a.type, *b.type);
        a.told = a.type.has_value();
        return a;
    }
    return a.type ? a : b;
}

FunctionTypes::Said FunctionTypes::read(std::string_view spelled, const TypeIn& where) {
    if (spelled.empty()) {
        return {};
    }
    if (spelled == extract::kNoFunction) {
        return {.told = true};
    }
    if (spelled == extract::kGivenArgument) {
        TypeIn holder = where;
        holder.argument = where.given;
        holder.argument_in = where.given_in;
        auto type = Wrappers(in_).argument(holder);
        return {.told = type.has_value(), .type = type};
    }
    auto type = Wrappers::read(
        spelled, {.type = {}, .file = where.file, .enclosing = where.enclosing, .at = where.at});
    if (type.argument == extract::kGivenArgument && type.type != extract::kFunctionType) {
        type.argument = where.given;
        type.argument_in = where.given_in;
    }
    type.given = where.given;
    type.given_in = where.given_in;
    return {.told = true, .type = type};
}

FunctionTypes::Said FunctionTypes::in_list(std::string_view list, std::uint32_t at,
                                           const TypeIn& where) {
    for (std::uint32_t place = 0;; ++place) {
        const auto end = extract::first_step(list);
        auto type = list.substr(0, end);
        const bool rest = type.starts_with(extract::kRestOf);
        if (rest) {
            type.remove_prefix(extract::kRestOf.size());
            if (const auto [name, element] = extract::wrapped(type); name == "Array") {
                return read(element, where);
            }
            const auto all = read(type, where); // `...all: Handlers`
            auto one = all.type ? in_.step(*all.type, extract::kIndexStep) : std::nullopt;
            return {.told = one.has_value(), .type = one};
        }
        if (place == at) {
            return read(type, where);
        }
        if (end == list.size()) {
            return {.told = true}; // it takes no more
        }
        list.remove_prefix(end + 1);
    }
}

FunctionTypes::Said FunctionTypes::of(const TypeIn& type, std::uint32_t at, int depth) {
    if (type.itself || depth > kDeepest || ++asked_ > kMostAsked) {
        return {};
    }
    if (type.type == extract::kFunctionType) {
        return in_list(type.argument, at, type);
    }
    if (type.type == extract::kOneOf) {
        Said out{.told = true};
        for (auto rest = type.argument; out.told && !rest.empty();) {
            const auto end = extract::first_step(rest);
            const auto one = read(rest.substr(0, end), type);
            out = both(out, one.type ? of(*one.type, at, depth + 1) : one);
            rest.remove_prefix(std::min(end + 1, rest.size()));
        }
        return out;
    }
    if (type.type.starts_with(extract::kInPlace)) {
        return {.told = true}; // its members say how it is used, none that it is called
    }
    if (const auto named = definition(type)) {
        return of_definition(*named, inside(*named, type), at, depth);
    }
    const auto* rules = in_.rec(type.file).type_rules;
    const auto* library = rules == nullptr ? nullptr : rules->wrapper(type.type);
    if (library != nullptr && library->through) { // `NonNullable<Handler>`
        const auto behind = Wrappers(in_).argument(type);
        return behind ? of(*behind, at, depth + 1) : Said{};
    }
    return {.told = library != nullptr}; // `Handler | Handler[]`: nobody calls a list
}

FunctionTypes::Said FunctionTypes::of_definition(SymRef definition, const TypeIn& given,
                                                 std::uint32_t at, int depth) {
    const auto& record = in_.rec(definition.file);
    const auto& facts = record.surface();
    const auto kind = facts.defs.kind[definition.def];
    if (extract::names_value(kind) || !extract::names_type(kind)) {
        return {.told = extract::names_type(kind)}; // nobody calls an object of a class
    }
    const auto list = facts.parameters_of(definition.def);
    if (list.starts_with(extract::kCalledAs)) {
        const auto as = list.substr(extract::kCalledAs.size());
        const auto other = read(as.substr(0, as.size() - 1), given);
        return other.type ? of(*other.type, at, depth + 1) : other;
    }
    auto out =
        list.empty() ? Said{.told = true} : in_list(list.substr(1, list.size() - 2), at, given);
    if (kind == DefKind::type && !list.empty()) {
        return out;
    }
    // What it extends has signatures too, and `type Same = Handler` those of that one.
    Lookup there(in_.ws_, definition.file, facts, in_.consulted_, in_.stems_);
    const auto bases = record.bases.find(definition.def);
    if (kind == DefKind::type && bases.empty()) {
        return {};
    }
    for (const auto row : bases) {
        const bool more = out.told && depth < kDeepest && ++asked_ <= kMostAsked;
        const auto base = more ? there.proven_base(row) : std::nullopt;
        if (!base) {
            return {};
        }
        out = both(out, of_definition(*base, inside(*base, {}), at, depth + 1));
    }
    return out;
}

FunctionTypes::Said FunctionTypes::of_function(SymRef function, std::uint32_t at,
                                               const TypeIn* on) {
    const auto& facts = in_.rec(function.file).surface();
    const auto& defs = facts.defs;
    TypeIn where{.type = {}, .file = function.file, .enclosing = function.def};
    const auto list = facts.parameters_of(function.def);
    if (on != nullptr && !on->argument.empty() &&
        list.find(extract::kGivenArgument) != std::string_view::npos &&
        definition(*on) == SymRef{function.file, defs.parent[function.def]}) {
        where.given = on->argument;
        where.given_in = place_of_argument(*on);
    }
    if (list.starts_with(extract::kCalledAs)) {
        const auto as = list.substr(extract::kCalledAs.size());
        const auto type = read(as.substr(0, as.size() - 1), where);
        return type.type ? of(*type.type, at, 1) : type;
    }
    if (!list.empty()) {
        return in_list(list.substr(1, list.size() - 2), at, where);
    }
    // `get: Routes`, `get changed(): Listen<Row>`: what is called is what it holds.
    const bool holds = may_hold_function(defs.kind[function.def]) ||
                       (defs.modifiers[function.def] & extract::modifier::getter) != 0;
    const auto type = holds ? in_.type_of(function) : std::nullopt;
    return type ? of(*type, at, 1) : Said{};
}

std::optional<TypeIn> FunctionTypes::taken(std::span<const SymRef> targets, std::uint32_t at,
                                           const TypeIn* on) {
    if (targets.empty() ||
        std::ranges::any_of(targets, [](SymRef t) { return t.def == extract::kNone; })) {
        return std::nullopt;
    }
    Said out{.told = true};
    for (const auto target : targets) {
        out = both(out, of_function(target, at, on));
        if (!out.told) {
            return std::nullopt;
        }
    }
    return out.type;
}

bool FunctionTypes::overloads(const Outcome& found) const {
    return found.kind == Outcome::Kind::candidates && !found.in_doubt &&
           (found.closed || found.alone == Provenance::resolved) &&
           ClosedSets::one_name(in_, found.targets);
}

std::optional<TypeIn> FunctionTypes::given(std::span<const SymRef> targets, const TypeIn* on) {
    auto all = Overloads(in_, Overloads::Passed::untold).with_inherited(targets);
    if (all.size() > 1 && on != nullptr && on->itself) { // `Use.kit()` is none of an object's
        std::erase_if(all, [&](SymRef t) {
            const auto& there = in_.rec(t.file);
            return marks_statics(there.language) && !there.is_static(t.def) &&
                   extract::is_member(there.surface(), t.def);
        });
    }
    std::optional<TypeIn> out;
    for (const auto target : all) {
        auto type = in_.type_of(target, on);
        if (type && out) {
            // `String`, in the files of a class and of its base: no type that is here.
            const bool library = type->file != out->file && type->type == out->type &&
                                 type->itself == out->itself && !definition(*type) &&
                                 !definition(*out);
            if (library) {
                type->argument = {}; // which `Row` a `List<Row>` holds, each file says
                type->argument_in.reset();
            } else {
                type = same(*out, *type);
            }
        }
        if (!type) {
            return std::nullopt;
        }
        out = type;
    }
    return out;
}

std::optional<TypeIn> FunctionTypes::given_bare(std::span<const SymRef> targets,
                                                std::string_view name, std::uint32_t enclosing) {
    if (in_.self_.language != "kotlin") {
        return given(targets);
    }
    std::vector<SymRef> all(targets.begin(), targets.end());
    const auto nearest = targets.front();
    if (nearest.def != extract::kNone &&
        extract::is_member(in_.rec(nearest.file).surface(), nearest.def)) {
        const auto outside = in_.by_name(name, extract::RefContext::call, extract::kNone);
        if (outside.kind == Outcome::Kind::external || outside.kind == Outcome::Kind::over_cap) {
            return std::nullopt; // an import of what is not here, or too many to say
        }
        if (!outside.in_doubt) { // else what has the name, and is seen from here by nothing
            all.insert(all.end(), outside.targets.begin(), outside.targets.end());
        }
    }
    std::vector<SymRef> meant;
    for (const auto t : all) {
        const auto extended = in_.kotlin().extends_what_is_around(t, enclosing);
        if (!extended) {
            return std::nullopt; // what it is called on may have one of its own
        }
        if (*extended) {
            meant.push_back(t);
        }
    }
    return given(meant);
}

} // namespace ulsp::analysis::resolve
