#include "argument_counts.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"

#include <algorithm>
#include <array>
#include <cstdint>

namespace ulsp::analysis::extract::detail {
namespace {

std::string_view type_of(TSNode node) {
    return ts_node_is_null(node) ? std::string_view{} : std::string_view(ts_node_type(node));
}

bool has_token(TSNode node, std::string_view token) {
    return !ts_node_is_null(child_of_type(node, token));
}

/// Kotlin's `vararg`, among the modifiers of a parameter.
bool varies(TSNode modifiers) {
    for (const TSNode modifier : parse::named_children(modifiers)) {
        if (type_of(modifier) == "parameter_modifier" && has_token(modifier, "vararg")) {
            return true;
        }
    }
    return false;
}

/// Between the name of a call and the call: `f` of `a?.b.f<T>(1)`.
bool of_callee(std::string_view type) {
    constexpr std::array types{
        std::string_view{"navigation_suffix"},
        std::string_view{"navigation_expression"},
        std::string_view{"member_access_expression"},
        std::string_view{"generic_name"},
        std::string_view{"member_binding_expression"},
        std::string_view{"field_expression"},
        std::string_view{"generic_function"},
        std::string_view{"conditional_access_expression"},
    };
    return std::ranges::find(types, type) != types.end();
}

/// Scala's `f { x => y }`, `f { case 1 => 2 }`, `f: x => y`: the block is one argument.
bool is_argument_block(std::string_view type) {
    return type == "block" || type == "case_block" || type == "colon_argument";
}

/// What the call of `name` passes in its first list. Kotlin's `f(1) { }` passes the block too.
std::optional<unsigned> passed_by(TSNode name) {
    auto call = parse::parent_of(name);
    while (of_callee(type_of(call))) {
        call = parse::parent_of(call);
    }
    const auto type = type_of(call);
    if (type == "infix_expression") {
        return 1; // `a move b`
    }
    if (type != "method_invocation" && type != "invocation_expression" &&
        type != "call_expression") {
        return std::nullopt;
    }
    const auto suffix = child_of_type(call, "call_suffix");
    std::optional<unsigned> count;
    for (const TSNode part : parse::named_children(ts_node_is_null(suffix) ? call : suffix)) {
        const auto kind = type_of(part);
        if (lists_arguments(kind)) {
            count = arguments_in(part);
            if (!count) {
                return std::nullopt;
            }
        } else if (kind == "annotated_lambda" || is_argument_block(kind)) {
            count = count.value_or(0) + 1;
        }
    }
    return count;
}

/// The first list of parameters of a function; null when it has none.
TSNode parameters_of(TSNode function) {
    const auto list = ts_node_child_by_field_name(function, "parameters", 10);
    return ts_node_is_null(list) ? child_of_type(function, "function_value_parameters") : list;
}

} // namespace

bool lists_arguments(std::string_view type) {
    return type == "argument_list" || type == "value_arguments" || type == "arguments";
}

TSNode child_of_type(TSNode node, std::string_view wanted) {
    for (const TSNode child : parse::children(node)) {
        if (type_of(child) == wanted) {
            return child;
        }
    }
    return {};
}

std::optional<unsigned> arguments_in(TSNode list) {
    if (ts_node_is_null(list) || ts_node_has_error(list) || has_token(list, "using")) {
        return std::nullopt;
    }
    unsigned count = 0;
    for (const TSNode argument : parse::named_children(list)) {
        if (ts_node_is_extra(argument)) {
            continue;
        }
        // `...args`. Kotlin's `*args` and Scala's `args: _*` can only be of a parameter that
        // takes any number.
        if (type_of(argument) == "spread_element") {
            return std::nullopt;
        }
        ++count;
    }
    return count;
}

std::optional<Takes> taken_by(TSNode list) {
    // Scala's `(implicit c: C)` is given by no call, or by one that has it all.
    if (ts_node_is_null(list) || ts_node_has_error(list) || has_token(list, "implicit") ||
        has_token(list, "using")) {
        return std::nullopt;
    }
    unsigned least = 0;
    unsigned most = 0;
    bool open = false;
    bool vararg = false; // a parameter among the others, that need not be given
    for (const TSNode child : parse::children(list)) {
        const auto type = type_of(child);
        if (type == "formal_parameter" || type == "parameter" || type == "class_parameter") {
            ++most;
            least += has_token(child, "=") ? 0U : 1U;
            vararg = vararg || has_token(child, "repeated_parameter_type") ||
                     (type == "class_parameter" && varies(child_of_type(child, "modifiers")));
        } else if (type == "=") { // Kotlin: beside the parameter it is the default of
            least -= least == 0 ? 0U : 1U;
        } else if (type == "parameter_modifiers") {
            vararg = vararg || varies(child);
        } else if (type == "spread_parameter" || type == "params") { // Java, C#
            open = true;
        }
    }
    least -= vararg && least != 0 ? 1U : 0U;
    return Takes{.least = least, .most = open || vararg ? std::nullopt : std::optional(most)};
}

void add_call(Arity& arity, std::uint32_t ref, TSNode name) {
    if (const auto passed = passed_by(name); passed && *passed < kAnyArity) {
        arity.call.push_back(ref);
        arity.passed.push_back(static_cast<std::uint8_t>(*passed));
    }
}

void add_function(Arity& arity, std::uint32_t def, TSNode function, bool on_first) {
    auto takes = taken_by(parameters_of(function));
    if (takes && on_first) {
        takes->least -= takes->least == 0 ? 0U : 1U;
    }
    if (takes && takes->most.value_or(takes->least) < kAnyArity) {
        arity.function.push_back(def);
        arity.least.push_back(static_cast<std::uint8_t>(takes->least));
        arity.most.push_back(takes->most ? static_cast<std::uint8_t>(*takes->most) : kAnyArity);
    }
}

} // namespace ulsp::analysis::extract::detail
