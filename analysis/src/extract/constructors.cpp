#include "constructors.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "def_attributes.hpp"

#include <optional>
#include <utility>

namespace ulsp::analysis::extract::detail {
namespace {

std::string_view type_of(TSNode node) {
    return ts_node_is_null(node) ? std::string_view{} : std::string_view(ts_node_type(node));
}

bool lists_arguments(std::string_view type) {
    return type == "argument_list" || type == "value_arguments" || type == "arguments";
}

/// The first child of that type, a token too; null when there is none.
TSNode child_of_type(TSNode node, std::string_view wanted) {
    for (const TSNode child : parse::children(node)) {
        if (type_of(child) == wanted) {
            return child;
        }
    }
    return {};
}

bool has_token(TSNode node, std::string_view token) {
    return !ts_node_is_null(child_of_type(node, token));
}

/// The arguments in `list`; nullopt when one stands for any number, or cannot be read.
std::optional<unsigned> passed(TSNode list) {
    if (ts_node_is_null(list) || ts_node_has_error(list)) {
        return std::nullopt;
    }
    unsigned count = 0;
    for (const TSNode argument : parse::named_children(list)) {
        if (ts_node_is_extra(argument)) {
            continue;
        }
        // `...args`. Kotlin's `*args` can only be a `vararg`'s, which takes one or more.
        if (type_of(argument) == "spread_element") {
            return std::nullopt;
        }
        ++count;
    }
    return count;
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

/// `1-2`: what a list of parameters can be given.
std::string range_of_list(TSNode list) {
    if (ts_node_is_null(list) || ts_node_has_error(list)) {
        return {};
    }
    unsigned least = 0;
    unsigned most = 0;
    bool open = false;
    bool vararg = false; // Kotlin's: a parameter among the others, that need not be given
    for (const TSNode child : parse::children(list)) {
        const auto type = type_of(child);
        if (type == "formal_parameter" || type == "parameter" || type == "class_parameter") {
            ++most;
            least += has_token(child, "=") ? 0U : 1U;
            vararg =
                vararg || (type == "class_parameter" && varies(child_of_type(child, "modifiers")));
        } else if (type == "=") { // Kotlin: beside the parameter it is the default of
            least -= least == 0 ? 0U : 1U;
        } else if (type == "parameter_modifiers") {
            vararg = vararg || varies(child);
        } else if (type == "spread_parameter" || type == "params") { // Java, C#
            open = true;
        }
    }
    least -= vararg && least != 0 ? 1U : 0U;
    return std::to_string(least) + "-" + (open || vararg ? std::string{} : std::to_string(most));
}

TSNode parameters_of(TSNode node) {
    return ts_node_child_by_field_name(node, "parameters", 10);
}

/// How many arguments the constructor at `node` takes, `1-2`, or `1-` when there is no most;
/// the same of a class whose head declares one (`class Item(val id: Int)`, `record Item(int
/// Id)`), and how many a constant of a Java enum passes, `1`. Empty: none of these.
std::string constructor_takes(TSNode node) {
    const auto type = type_of(node);
    if (type == "constructor_declaration") { // Java, C#
        return range_of_list(parameters_of(node));
    }
    if (type == "secondary_constructor") {
        return range_of_list(child_of_type(node, "function_value_parameters"));
    }
    if (type == "compact_constructor_declaration") { // `Item { }` in its record's body
        return range_of_list(parameters_of(parse::parent_of(parse::parent_of(node))));
    }
    if (type == "enum_constant") {
        const TSNode list = ts_node_child_by_field_name(node, "arguments", 9);
        const auto count = ts_node_is_null(list) ? std::optional(0U) : passed(list);
        return count ? std::to_string(*count) : std::string{};
    }
    if (type == "record_declaration" && !ts_node_is_null(parameters_of(node))) { // Java's
        const TSNode body = ts_node_child_by_field_name(node, "body", 4);
        const bool written =
            !ts_node_is_null(child_of_type(body, "compact_constructor_declaration"));
        return written ? std::string{} : range_of_list(parameters_of(node));
    }
    if (type == "class_declaration" || type == "record_declaration" ||
        type == "struct_declaration") {
        const TSNode kotlin = child_of_type(node, "primary_constructor");
        const TSNode list =
            ts_node_is_null(kotlin) ? child_of_type(node, "parameter_list") : kotlin;
        return range_of_list(list);
    }
    return {};
}

/// `1-2` of `def area(shape, by \\ 1) when by > 0`, `1-1` of `@callback area(t()) :: float()`.
std::string elixir_function_takes(TSNode node) {
    const TSNode call =
        type_of(node) == "unary_operator" ? ts_node_child_by_field_name(node, "operand", 7) : node;
    TSNode head = ts_node_named_child(child_of_type(call, "arguments"), 0);
    while (type_of(head) == "binary_operator" &&
           (has_token(head, "when") || has_token(head, "::"))) {
        head = ts_node_child_by_field_name(head, "left", 4);
    }
    if (type_of(head) == "identifier") {
        return "0-0";
    }
    const TSNode list = child_of_type(head, "arguments");
    const auto taken = type_of(head) == "call" ? passed(list) : std::nullopt;
    if (!taken) {
        return {};
    }
    const auto most = *taken;
    auto least = most;
    for (const TSNode argument : parse::named_children(list)) {
        least -= type_of(argument) == "binary_operator" && has_token(argument, "\\\\") ? 1U : 0U;
    }
    return std::to_string(least) + "-" + std::to_string(most);
}

} // namespace

ConstructorCall constructor_call(TSNode name) {
    const auto type = type_of(name);
    const bool head = type != "arguments" && lists_arguments(type);
    if (!head && type != "super" && type != "this" && type != "base") {
        return {};
    }
    TSNode list = name;
    if (!head) {
        list = {};
        for (const TSNode part : parse::named_children(parse::parent_of(name))) {
            list = lists_arguments(type_of(part)) ? part : list;
        }
    }
    std::string receiver(type == "this" ? kOwnConstructor : kBaseConstructor);
    if (const auto count = passed(list)) {
        receiver += '/';
        receiver += std::to_string(*count);
    }
    return {.name = head ? std::string_view{"super"} : type,
            .receiver = std::move(receiver),
            .head = head};
}

Range place_of(const ConstructorCall& call, TSNode name, std::string_view source, parse::Cut cut) {
    auto range = range_of(name, source, cut);
    if (call.head) {
        range.bytes.end = range.bytes.begin + 1;
        range.end_line = range.start_line;
        range.end_col = range.start_col + 1;
    }
    return range;
}

std::string arguments_told(std::string_view language, DefKind kind, TSNode node) {
    if (language == "elixir") {
        return callable(kind) ? elixir_function_takes(node) : std::string{};
    }
    const bool several = language == "java" || language == "csharp" || language == "kotlin";
    return several ? constructor_takes(node) : std::string{};
}

} // namespace ulsp::analysis::extract::detail
