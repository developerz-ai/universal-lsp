#include "wrappers.hpp"

#include "analysis/extract/type_hints.hpp"
#include "global_types.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using extract::DefKind;
using extract::kSyntaxStep;

/// `Arc<Mutex<Row>>`, and `type A = B<C>;` behind it: no deeper than anybody writes, and no
/// cycle of broken source (`type A<T> = A<T>;`).
constexpr int kDeepest = 6;

bool lists(const std::vector<std::string>& steps, std::string_view step) {
    return std::ranges::find(steps, step) != steps.end();
}

} // namespace

TypeIn Wrappers::read(std::string_view hint, TypeIn where) {
    const auto [spelled, argument] = extract::wrapped(hint.substr(0, extract::first_step(hint)));
    const auto [places, type] = extract::written(spelled);
    where.type = type;
    where.argument = argument;
    where.argument_in.reset();
    where.library = false;
    where.also = places;
    if (!places.empty() && places != extract::kManyPlaces) {
        if (!argument.empty()) { // it says its own place, seen from the hint's
            where.argument_in =
                TypeIn::Place{.file = where.file, .enclosing = where.enclosing, .at = where.at};
        }
        where.enclosing = extract::next_place(where.also);
        where.at = extract::kNone;
    }
    return where;
}

std::optional<TypeIn> Wrappers::argument(const TypeIn& in) {
    if (in.argument.empty()) {
        return std::nullopt;
    }
    TypeIn where{.type = {}, .file = in.file, .enclosing = in.enclosing, .at = in.at};
    if (in.argument_in) {
        where.file = in.argument_in->file;
        where.enclosing = in.argument_in->enclosing;
        where.at = in.argument_in->at;
    }
    const auto end = extract::first_step(in.argument);
    if (end == in.argument.size() && !in.argument.ends_with("()")) {
        return read(in.argument, where);
    }
    // `Arc::new(open())`: what is in it is a path, for another file to say.
    if (lookup_.walks_ >= Lookup::kMaxWalks) {
        return std::nullopt;
    }
    Lookup there(lookup_.ws_, where.file, lookup_.rec(where.file).surface(), lookup_.consulted_,
                 lookup_.stems_);
    there.at_ = where.at;
    there.walks_ = static_cast<std::uint8_t>(lookup_.walks_ + 1);
    return there.follow(in.argument, where, false);
}

std::optional<Wrappers::Opened> Wrappers::open(TypeIn in) {
    auto& ws = lookup_.ws_;
    for (int hops = 0; hops < kDeepest; ++hops) {
        const auto* rules = lookup_.rec(in.file).type_rules;
        if (rules == nullptr || rules->wrappers.empty() || in.itself ||
            in.type.starts_with(extract::kInPlace) || in.type == GlobalTypes::kOfWindow) {
            return std::nullopt;
        }
        const auto* rule = rules->wrapper(in.type);
        if (rule != nullptr && (in.library || in.type == "[]")) {
            return Opened{.rule = rule, .in = in};
        }
        const auto name = extract::untagged(in.type);
        const auto leaf = name.substr(name.find_last_of(":.") + 1);
        const auto sid = lookup_.consult(
            rules->style == types::Style::csharp ? leaf.substr(0, leaf.find('`')) : leaf);
        const bool renamed = std::ranges::any_of(
            ws.names.by_name(sid), [](const NameEntry& e) { return e.kind == DefKind::type; });
        if (rule == nullptr && !renamed) {
            return std::nullopt; // most types: a class of the workspace
        }
        Lookup there(ws, in.file, lookup_.rec(in.file).surface(), lookup_.consulted_,
                     lookup_.stems_);
        there.at_ = in.at;
        auto named = there.types_named(in.type, in.enclosing);
        if (there.self_.unseen_names == extract::UnseenNames::es_module) {
            named = meant_as(ws, std::move(named), extract::RefContext::type);
        }
        if (!named.found()) {
            return rule == nullptr ? std::nullopt : std::optional(Opened{.rule = rule, .in = in});
        }
        const auto target = named.targets.empty() ? SymRef{} : named.targets.front();
        if (!named.certain() || target.def == extract::kNone) {
            return std::nullopt;
        }
        const auto& facts = lookup_.rec(target.file).surface();
        const auto stands_for = facts.str(facts.defs.type[target.def]);
        if (facts.defs.kind[target.def] != DefKind::type ||
            extract::wrapped(stands_for).argument.empty()) {
            return std::nullopt;
        }
        auto next = read(stands_for, {.type = {}, .file = target.file, .enclosing = target.def});
        if (next.argument == extract::kGivenArgument) {
            next.argument = in.argument;
            next.argument_in = in.argument_in.value_or(
                TypeIn::Place{.file = in.file, .enclosing = in.enclosing, .at = in.at});
        }
        in = next;
    }
    return std::nullopt;
}

bool Wrappers::extended(const TypeIn& in, std::string_view name) {
    const auto& record = lookup_.rec(in.file);
    const auto type = in.type.substr(in.type.find_last_of(":.") + 1);
    lookup_.consult(type); // DefinitionReaders: who asks for a member of it asked for the type
    const auto whole =
        lookup_.ws_.strings.find(std::string(type) + std::string(record.sep) + std::string(name));
    // C#, Kotlin: an extension is written for any type, and which is not read here.
    auto& ws = lookup_.ws_;
    if (ws.names.extensions(record.family, lookup_.consult(name), ws.records) != nullptr) {
        return true;
    }
    return whole && std::ranges::any_of(lookup_.ws_.names.by_qname(*whole),
                                        [&](const auto& e) { return e.family == record.family; });
}

/// What `step` gives of the library type `type` itself; nullopt: `rule` says nothing of it.
std::optional<std::optional<TypeIn>> Wrappers::gives(const types::WrapperRule& rule,
                                                     const TypeIn& type, std::string_view step) {
    // `clone()~`: what every value has, a wrapper of its own.
    if (step.ends_with('~')) {
        return type;
    }
    const bool syntax = step.starts_with(kSyntaxStep);
    std::string bare; // `at;=0()` without what is passed
    if (const auto call = extract::called(step); step.ends_with("()") && !call.name.empty()) {
        bare = std::string(call.name) + "()";
    }
    const auto plain = syntax ? step.substr(1) : bare.empty() ? step : std::string_view(bare);
    const auto passed = syntax && plain.starts_with(extract::kPassedTo) ? plain.substr(1) : "";
    const auto name = !passed.empty()         ? extract::passed_to(passed).method
                      : plain.ends_with("()") ? plain.substr(0, plain.size() - 2)
                                              : plain;
    if ((!syntax || !passed.empty()) && extended(type, name)) {
        return std::optional<TypeIn>{};
    }
    if (!passed.empty()) {
        if (!lists(rule.passes, passed)) {
            return std::nullopt; // the outer one: `rule` says nothing, what is behind it may
        }
        return argument(type);
    }
    if (lists(rule.gives, plain)) {
        return argument(type);
    }
    if (lists(rule.keeps, plain)) {
        return type;
    }
    for (const auto& makes : rule.makes) {
        if (lists(makes.by, plain)) {
            auto made = type;
            made.type = makes.type;
            made.library = true;
            made.argument_in = type.argument_in.value_or(
                TypeIn::Place{.file = type.file, .enclosing = type.enclosing, .at = type.at});
            return made;
        }
    }
    return std::nullopt;
}

std::optional<std::optional<TypeIn>> Wrappers::step(const TypeIn& in, std::string_view step) {
    auto at = in;
    // A loop, as in holder(): `type Loop = Arc<Loop>;` reads through itself for ever.
    for (int hops = 0; hops < kDeepest; ++hops) {
        const auto opened = open(at);
        if (!opened && hops == 0) {
            return std::nullopt;
        }
        if (!opened) {
            return lookup_.step(at, step);
        }
        const auto& [rule, type] = *opened;
        if (auto given = gives(*rule, type, step)) {
            return given;
        }
        const auto behind = rule->through ? argument(type) : std::nullopt;
        if (!behind) {
            break;
        }
        at = *behind;
    }
    return std::optional<TypeIn>{};
}

std::optional<TypeIn> Wrappers::holder(TypeIn in, std::string_view name, bool called) {
    for (int hops = 0; hops < kDeepest; ++hops) {
        const auto opened = open(in);
        if (!opened) {
            return in;
        }
        const auto& [rule, type] = *opened;
        const auto step = std::string(name) + (called ? "()" : "");
        const bool own =
            lists(rule->gives, step) || lists(rule->keeps, step) ||
            std::ranges::any_of(rule->makes, [&](const auto& m) { return lists(m.by, step); }) ||
            (called && std::ranges::any_of(rule->passes, [&](const auto& entry) {
                 return extract::passed_to(entry).method == name;
             }));
        if (own || extended(type, name) || !rule->through) {
            return std::nullopt;
        }
        const auto behind = argument(type);
        if (!behind) {
            return std::nullopt;
        }
        in = *behind;
    }
    return std::nullopt;
}

} // namespace ulsp::analysis::resolve
