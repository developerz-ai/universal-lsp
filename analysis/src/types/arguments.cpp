#include "arguments.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/query_runner.hpp"
#include "generator.hpp"

#include <algorithm>
#include <array>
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

} // namespace

std::optional<PassedArguments::Arguments> passed_arguments(TSNode call, std::string_view source,
                                                           std::span<const TermId> types) {
    constexpr std::uint32_t kMostArguments = 16; // read once for each function among them
    const auto list = field(call, "arguments");
    if (type_of(list) != "arguments" || ts_node_named_child_count(list) > kMostArguments ||
        !ts_node_is_null(field(call, "type_arguments"))) {
        return std::nullopt;
    }
    using Mark = std::pair<std::string_view, std::string_view>;
    static constexpr std::array kMarks{
        Mark{"string", "s"},    Mark{"template_string", "s"}, Mark{"number", "n"},
        Mark{"true", "t"},      Mark{"false", "f"},           Mark{"null", "u"},
        Mark{"undefined", "u"}, Mark{"array", "a"},           Mark{"object", "o"},
        Mark{"regex", "O"},     Mark{"new_expression", "O"}};
    PassedArguments::Arguments out;
    for (const TSNode each : parse::named_children(list)) {
        const auto kind = type_of(each);
        if (ts_node_is_extra(each)) {
            continue;
        }
        if (kind == "spread_element") {
            return std::nullopt;
        }
        const auto text = parse::node_text(each, source);
        const bool big = kind == "number" && text.ends_with('n'); // `1n`
        auto mark = kind == "string"           ? extract::passed_text(text)
                    : kind == "number" && !big ? extract::passed_number(text)
                    : kind == "arrow_function" || kind == "function_expression"
                        ? function_mark(each)
                        : std::string{};
        const auto known = std::ranges::find(kMarks, kind, &Mark::first);
        if (mark.empty() && known != kMarks.end() && !big) {
            mark = known->second;
        }
        if (mark.empty() && types.empty()) {
            mark = "x";
        }
        out.push_back({.mark = std::move(mark), .type = 0});
    }
    if (!types.empty() && types.size() != out.size()) {
        return std::nullopt;
    }
    for (std::size_t i = 0; i < types.size(); ++i) {
        out[i].type = types[i];
    }
    return out;
}

TermId called_as(Solver& solver, TermId given, std::optional<PassedArguments::Arguments> passed,
                 const Provenance& why) {
    auto& store = solver.store();
    const auto out = store.fresh_var(solver.level());
    const auto call = solver.add({.kind = ConstraintKind::equal,
                                  .a = out,
                                  .b = given,
                                  .member = 0,
                                  .first = 0,
                                  .count = 0,
                                  .why = why});
    if (passed) {
        store.passed().passes(call, std::move(*passed));
    }
    store.passed().gives(given, call);
    return out;
}

std::string_view returned(TSNode function, std::string_view source) {
    return parse::node_text(field(function, "return_type"), source);
}

std::vector<std::string_view> several_signatures(std::span<const TSNode> members,
                                                 std::string_view source) {
    std::vector<std::string_view> out;
    std::string_view last;
    std::string_view gives;
    for (const TSNode each : members) {
        const bool method = !ts_node_is_null(field(each, "parameters"));
        const auto name = method ? parse::node_text(field(each, "name"), source) : "";
        const auto type = returned(each, source);
        if (!name.empty() && name == last && !type.empty() && !gives.empty() && type != gives) {
            out.push_back(name);
        }
        last = name;
        gives = type;
    }
    return out;
}

bool Generator::trailing(TSNode n, const NodeRule& r, std::string_view callee, int depth) {
    const auto cut = r.arguments.find('/');
    const auto holder = part(n, std::string_view(r.arguments).substr(0, cut));
    const auto arguments = field(n, r.arguments);
    bool any = false;
    const auto walk = [&] {
        for (const auto c : named(holder)) {
            if (!ts_node_eq(c, arguments)) {
                visit(c, depth + 1);
                any = true;
            }
        }
    };
    if (std::ranges::find(rules_.rebinds_self, callee) != rules_.rebinds_self.end()) {
        on_other_self(walk);
    } else if (rules_.library_block(callee)) {
        self_.push_back(store_.unknown()); // `this`; a bare name stays the class's
        walk();
        self_.pop_back();
    } else {
        walk();
    }
    return any;
}

} // namespace ulsp::analysis::types::detail
