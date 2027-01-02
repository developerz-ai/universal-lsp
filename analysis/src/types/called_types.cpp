#include "called_types.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/query_runner.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <tuple>
#include <utility>

namespace ulsp::analysis::types::detail {
namespace {

using parse::field;
using parse::type_of;

/// `c2` of `(row, at) => { ... }`, whose parameters are what the signature says; `c` of a function
/// that says a type itself, or takes any number.
std::string function_mark(TSNode function) {
    if (!ts_node_is_null(field(function, "parameter"))) { // `row => ...`
        return "c1";
    }
    std::size_t count = 0;
    for (const TSNode each : parse::named_children(field(function, "parameters"))) {
        if (ts_node_is_extra(each)) {
            continue;
        }
        const auto pattern = type_of(each) == "required_parameter" ? field(each, "pattern") : each;
        const auto kind = type_of(pattern);
        if ((kind != "identifier" && kind != "object_pattern" && kind != "array_pattern") ||
            !ts_node_is_null(field(each, "type")) || !ts_node_is_null(field(each, "value"))) {
            return "c";
        }
        ++count;
    }
    return "c" + std::to_string(count);
}

/// The mark of an argument whose text tells what it is; empty for any other.
std::string written_mark(TSNode argument, std::string_view source) {
    using Mark = std::pair<std::string_view, std::string_view>;
    static constexpr std::array kMarks{
        Mark{"template_string", "s"}, Mark{"number", "n"}, Mark{"true", "t"},
        Mark{"false", "f"},           Mark{"null", "u"},   Mark{"undefined", "u"},
        Mark{"array", "a"},           Mark{"object", "o"}, Mark{"regex", "O"},
        Mark{"new_expression", "O"},
    };
    const auto kind = type_of(argument);
    const auto text = parse::node_text(argument, source);
    if (kind == "string") {
        const auto literal = extract::plain_text(text);
        return literal.empty() ? "s" : literal;
    }
    if (kind == "arrow_function" || kind == "function_expression") {
        return function_mark(argument);
    }
    const auto known = std::ranges::find(kMarks, kind, &Mark::first);
    const bool big = kind == "number" && text.ends_with('n'); // `1n`
    return std::string(known == kMarks.end() || big ? std::string_view{} : known->second);
}

} // namespace

std::string CalledTypes::mark(TSNode argument, TermId type) const {
    if (auto written = written_mark(argument, source_); !written.empty()) {
        return written;
    }
    // As it is: a `string | null` that is known to be null by then is no string.
    const auto& t = store_.term(store_.shallow_const(type));
    const auto name = t.kind == TermKind::prim || t.kind == TermKind::nominal ? store_.name(t.name)
                                                                              : std::string_view{};
    if (t.kind == TermKind::nominal) {
        return !name.empty() && name == array_ ? "A" : "x";
    }
    return t.kind == TermKind::function ? "C"
           : name == "string"           ? "S"
           : name == "number"           ? "N"
           : name == "boolean"          ? "B"
                                        : "x";
}

const std::string& CalledTypes::passed(std::uint32_t call) {
    const auto [known, fresh] = passed_.try_emplace(call, extract::kNotTold);
    if (fresh) {
        const auto& calls = store_.passed().calls();
        const auto at =
            std::ranges::lower_bound(calls, call, {}, &PassedArguments::Call::constraint);
        if (at != calls.end() && at->constraint == call) {
            known->second = arguments(*at);
        }
    }
    return known->second;
}

std::span<const TermId> CalledTypes::types(const PassedArguments::Call& call) {
    const auto& noted = store_.passed();
    if (call.count != 0) {
        return noted.types(call);
    }
    if (!typed_) {
        typed_.emplace();
        for (std::size_t i = 0; i < noted.calls().size(); ++i) {
            if (noted.calls()[i].count != 0) {
                typed_->insert_or_assign(noted.calls()[i].node.id, i);
            }
        }
    }
    const auto known = typed_->find(call.node.id);
    return known == typed_->end() ? std::span<const TermId>{}
                                  : noted.types(noted.calls()[known->second]);
}

std::string CalledTypes::arguments(const PassedArguments::Call& call) {
    constexpr std::uint32_t kMostArguments = 16;
    const auto list = field(call.node, "arguments");
    if (type_of(list) != "arguments" || ts_node_named_child_count(list) > kMostArguments ||
        !ts_node_is_null(field(call.node, "type_arguments"))) {
        return std::string(extract::kNotTold); // `make<Row>()`, and a template behind a name
    }
    const auto given = types(call);
    std::string out;
    std::size_t place = 0;
    for (const TSNode each : parse::named_children(list)) {
        if (ts_node_is_extra(each)) {
            continue;
        }
        if (type_of(each) == "spread_element") {
            return std::string(extract::kNotTold);
        }
        out += place == 0 ? "" : std::string(1, extract::kPasses);
        out += mark(each, place < given.size() ? given[place] : store_.unknown());
        ++place;
    }
    return out;
}

void CalledTypes::Ways::add(std::string_view way) {
    constexpr std::size_t kMostWays = 8;
    const auto at = std::ranges::lower_bound(ways_, way);
    if (told_ && (at == ways_.end() || *at != way)) {
        ways_.emplace(at, way);
        told_ = ways_.size() <= kMostWays && way != extract::kNotTold;
    }
}

Sym CalledTypes::named(const Term& t, const Ways& ways) {
    const std::string name(store_.display_name(t.name));
    const auto open = std::min(name.rfind('('), name.size());
    std::string passed;
    if (!ways.told()) {
        // `on(1)`, what some call of it takes second, says by itself that it is not told which.
        const bool taken = name.size() > open + 2;
        passed = taken ? "" : extract::kPasses + std::string(extract::kNotTold);
    } else if (const auto& all = ways.all();
               all.size() > 1 || !all.front().empty()) { // `make()` passes nothing
        for (const auto& way : all) {
            passed += (&way == &all.front() ? extract::kPasses : extract::kOrPasses) + way;
        }
    }
    if (passed.empty()) {
        return t.name;
    }
    const auto said = name.substr(0, open) + passed + name.substr(open);
    const auto at = store_.declared_at(t.name); // of a function in a function
    return at == kNoId ? store_.intern(said) : store_.scoped_name(said, at);
}

CalledTypes::CalledTypes(TypeStore& store, Solver& solver, std::string_view array,
                         std::string_view source)
    : store_(store), solver_(solver), array_(array), source_(source), made_(store.passed().made()) {
    const auto key = [](const PassedArguments::Made& each) {
        return std::tuple(each.result, each.call);
    };
    std::ranges::sort(made_, {}, key);
    const auto again = std::ranges::unique(made_, {}, key); // solved twice
    made_.erase(again.begin(), again.end());
    // A receiver is a term before what is read of it is one.
    for (std::size_t from = 0; from < made_.size();) {
        const auto result = made_[from].result;
        Ways ways;
        for (; from < made_.size() && made_[from].result == result; ++from) {
            if (ways.told()) { // each is read in the tree: a test file has thousands of one
                ways.add(passed(made_[from].call));
            }
        }
        solver_.name(result, named(store_.term(result), ways));
    }
    for (auto each : store.passed().came()) {
        if (may_be_given(each.term)) {
            each.variable = store.find(each.variable);
            came_.push_back(each);
        }
    }
    std::ranges::stable_sort(came_, {}, &Came::variable);
}

bool CalledTypes::may_be_given(TermId type) const {
    const Term& t = store_.term(type);
    return t.kind == TermKind::foreign || t.kind == TermKind::external ||
           (t.kind == TermKind::nominal && store_.name(t.name).ends_with(')'));
}

TermId CalledTypes::of(TermId origin, TermId type) {
    if (came_.empty() || store_.term(type).kind == TermKind::unknown) {
        return type; // in doubt, for one
    }
    const auto solved = store_.shallow(origin);
    if (!may_be_given(solved)) {
        return type;
    }
    const auto out = named(solved, origin, 0);
    return out == solved ? type : out;
}

std::span<const PassedArguments::Came> CalledTypes::came_to(TermId origin) {
    const Term& t = store_.term(origin);
    if (t.kind != TermKind::var) {
        return {};
    }
    const auto variable = store_.find(t.name);
    const auto first = std::ranges::lower_bound(came_, variable, {}, &Came::variable);
    const auto last = std::find_if(first, came_.end(),
                                   [&](const Came& each) { return each.variable != variable; });
    return {first, last};
}

TermId CalledTypes::receiver(TermId type, std::uint32_t reason, int depth) {
    const auto on = store_.args(type)[0];
    const auto any = solver_.zonk(on);
    const auto& log = solver_.log();
    const auto as_read = [&](TermId origin) {
        const auto one = store_.shallow(origin) == on ? named(on, origin, depth + 1) : on;
        return one == on ? any : one;
    };
    const auto& c = log[reason];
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
            const auto one = of.kind == ConstraintKind::member_read ? as_read(of.a) : any;
            out = out == kNoId || out == one ? one : any;
        }
        return out == kNoId ? any : out;
    }
    case ConstraintKind::equal:
    case ConstraintKind::flows:
    case ConstraintKind::member_write:
    case ConstraintKind::construct:
    case ConstraintKind::agree:
    case ConstraintKind::narrow:
        break;
    }
    return any;
}

TermId CalledTypes::named(TermId type, TermId origin, int depth) {
    const auto came = came_to(origin);
    if (came.empty() || depth > kDeepest ||
        std::ranges::any_of(came, [&](const Came& each) { return each.term != type; })) {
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
    Ways ways;
    for (const auto& each : came) {
        const std::tuple call(type, each.reason);
        told = told && std::ranges::binary_search(made_, call, {}, [](const auto& made) {
                   return std::tuple(made.result, made.call);
               });
        if (told && ways.told()) {
            ways.add(passed(each.reason));
        }
        if (member) {
            const auto one = receiver(type, each.reason, depth);
            on = on == kNoId || on == one ? one : solver_.zonk(store_.args(type)[0]);
        }
    }
    const auto name = told ? named(t, ways) : store_.term(solver_.zonk(type)).name;
    const auto out = member                         ? store_.foreign(name, on)
                     : t.kind == TermKind::external ? store_.external(name)
                                                    : store_.nominal(name);
    known_.emplace(variable, out);
    return out;
}

} // namespace ulsp::analysis::types::detail
