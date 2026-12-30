#include "called_types.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/types/infer.hpp"

#include <algorithm>
#include <cstddef>

namespace ulsp::analysis::types {
namespace detail {

std::optional<std::string> marks_of(const TypeStore& store, std::string_view array,
                                    std::span<const PassedArguments::Arguments> calls) {
    const auto mark = [&](const PassedArguments::Argument& argument) -> std::string {
        if (!argument.mark.empty()) {
            return argument.mark;
        }
        // As it is: a `string | null` that is known to be null by then is no string.
        const auto& t = store.term(store.shallow_const(argument.type));
        const auto name = t.kind == TermKind::prim || t.kind == TermKind::nominal
                              ? store.name(t.name)
                              : std::string_view{};
        if (t.kind == TermKind::function) {
            return "C";
        }
        if (t.kind == TermKind::nominal) {
            return !name.empty() && name == array ? "A" : "x";
        }
        return name == "string" ? "S" : name == "number" ? "N" : name == "boolean" ? "B" : "x";
    };
    constexpr std::size_t kMostWays = 8;
    std::vector<std::string> ways;
    for (const auto& arguments : calls) {
        std::string one;
        for (const auto& argument : arguments) {
            one += (&argument == &arguments.front() ? "" : ";") + mark(argument);
        }
        if (std::ranges::find(ways, one) == ways.end()) {
            ways.push_back(std::move(one));
        }
    }
    if (ways.empty() || ways.size() > kMostWays) {
        return std::nullopt;
    }
    std::ranges::sort(ways); // by what is written, not where
    std::string out;
    for (const auto& way : ways) {
        out += (&way == &ways.front() ? extract::kPasses : extract::kOrPasses) + way;
    }
    return out;
}

std::string marked(std::string_view step, std::string_view marks) {
    std::string out(step);
    return out.insert(std::min(step.rfind('('), step.size()), marks);
}

CalledTypes::CalledTypes(TypeStore& store, const Solver& solver, std::string_view array)
    : store_(store), solver_(solver), array_(array) {
    for (auto each : store.passed().came()) {
        const auto& t = store.term(each.term);
        if (t.kind == TermKind::foreign || t.kind == TermKind::external ||
            (t.kind == TermKind::nominal && store.name(t.name).ends_with(')'))) {
            each.variable = store.find(each.variable);
            came_.push_back(each);
        }
    }
    std::ranges::stable_sort(came_, {}, &PassedArguments::Came::variable);
}

std::span<const PassedArguments::Came> CalledTypes::came_to(TermId origin) {
    const Term& t = store_.term(origin);
    if (t.kind != TermKind::var) {
        return {};
    }
    const auto found =
        std::ranges::equal_range(came_, store_.find(t.name), {}, &PassedArguments::Came::variable);
    return {found.begin(), found.end()};
}

TermId CalledTypes::receiver(TermId type, std::uint32_t reason, int depth) {
    const auto on = store_.args(type)[0];
    const auto& log = solver_.log();
    const auto& c = log[reason];
    const auto as_read = [&](TermId origin) {
        return store_.shallow(origin) == on ? named(on, origin, depth + 1) : on;
    };
    switch (c.kind) {
    case ConstraintKind::member_read:
    case ConstraintKind::await_:
    case ConstraintKind::element:
    case ConstraintKind::unwrap:
        return as_read(c.a);
    case ConstraintKind::call: { // of `repo.find`, which was read of `repo`
        auto out = kNoId;
        for (const auto& read : came_to(c.a)) {
            const auto& of = log[read.reason];
            const auto one = of.kind == ConstraintKind::member_read ? as_read(of.a) : on;
            out = out == kNoId || out == one ? one : on;
        }
        return out == kNoId ? on : out;
    }
    case ConstraintKind::equal:
    case ConstraintKind::flows:
    case ConstraintKind::member_write:
    case ConstraintKind::construct:
    case ConstraintKind::agree:
    case ConstraintKind::narrow:
        break;
    }
    return on;
}

TermId CalledTypes::named(TermId type, TermId origin, int depth) {
    const auto came = came_to(origin);
    if (came.empty() || depth > kDeepest ||
        std::ranges::any_of(came, [&](const auto& each) { return each.term != type; })) {
        return type;
    }
    const auto variable = came.front().variable;
    if (const auto known = known_.find(variable); known != known_.end()) {
        return known->second;
    }
    const Term t = store_.term(type);
    const bool member = t.kind == TermKind::foreign;
    auto on = kNoId;
    bool told = true;
    std::vector<PassedArguments::Arguments> calls;
    for (const auto& each : came) {
        const auto* passed = store_.passed().passed_for(type, each.reason);
        told = told && passed != nullptr;
        if (told) {
            calls.push_back(*passed);
        }
        if (member) {
            const auto one = receiver(type, each.reason, depth);
            on = on == kNoId || on == one ? one : store_.args(type)[0];
        }
    }
    const auto marks = told ? marks_of(store_, array_, calls) : std::nullopt;
    const auto name = marks ? store_.intern(marked(store_.name(t.name), *marks)) : t.name;
    const auto out = member                         ? store_.foreign(name, on)
                     : t.kind == TermKind::external ? store_.external(name)
                                                    : store_.nominal(name);
    if (!marks) {
        store_.passed().also(out, type);
    }
    known_.emplace(variable, out);
    return out;
}

} // namespace detail

std::string FileTypes::with_passed(TermId type, std::string_view step) const {
    const auto open = step.rfind('(');
    if (rules_.style != Style::typescript || open == std::string_view::npos || open == 0 ||
        !step.ends_with(')') || step.starts_with(extract::kSyntaxStep) ||
        step.starts_with(extract::kProvidedType)) {
        return std::string(step);
    }
    const std::string call(step.substr(0, std::min(step.find(extract::kPasses), open)));
    const auto rest = step.substr(open);
    const auto name = store_.name(store_.term(type).name);
    const auto at = name.find(extract::kPasses);
    // `on(1)`, what some call of it takes second, says by itself that it is not told which.
    const auto any = rest == "()" ? extract::kPasses + std::string(extract::kNotTold) : "";
    const auto marks =
        at != std::string_view::npos
            ? std::string(name.substr(at, std::min(name.rfind('('), name.size()) - at))
            : detail::marks_of(store_, rules_.array_type, store_.passed().of(type)).value_or(any);
    return call + (marks.size() == 1 ? "" : marks) + std::string(rest); // `make()` passes nothing
}

} // namespace ulsp::analysis::types
