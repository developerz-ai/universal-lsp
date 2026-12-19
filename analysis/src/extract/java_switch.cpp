#include "java_switch.hpp"

#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "bindings.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

using Text = std::string_view;

Text kind(TSNode node) {
    return ts_node_is_null(node) ? Text{} : Text(ts_node_type(node));
}

TSNode field(TSNode node, Text name) {
    return ts_node_child_by_field_name(node, name.data(), static_cast<std::uint32_t>(name.size()));
}

/// The dotted name a type is spelled with, from its identifiers alone: `java . lang .
/// Integer` is `java.lang.Integer`. Empty when anything else is in it (an annotation).
/// A name nests one node per dot, as deep as the file spells it: walked on a
/// stack of its own, not the thread's.
std::string dotted(TSNode type, Text source) {
    std::string name;
    std::vector<TSNode> pending{type};
    while (!pending.empty()) {
        const auto node = pending.back();
        pending.pop_back();
        if (kind(node) == "type_identifier") {
            name.append(name.empty() ? "" : ".").append(parse::node_text(node, source));
            continue;
        }
        const auto count = ts_node_named_child_count(node);
        if (count == 0) {
            return {};
        }
        for (auto i = count; i > 0; --i) {
            pending.push_back(ts_node_named_child(node, i - 1));
        }
    }
    return name;
}

} // namespace

JavaSwitches::Type JavaSwitches::type_of(TSNode type, TSNode value) const {
    const auto spelled = kind(type);
    if (spelled == "integral_type" || spelled == "floating_point_type" ||
        spelled == "boolean_type") {
        return Type::constant;
    }
    if (spelled != "type_identifier" && spelled != "scoped_type_identifier") {
        return Type::unknown;
    }
    auto spelling = dotted(type, source_);
    Text name = spelling;
    if (name.empty()) {
        return Type::unknown;
    }
    if (name == "var") {
        const auto given = kind(value);
        return given == "string_literal" || given == "character_literal" ||
                       given.ends_with("_integer_literal")
                   ? Type::constant
                   : Type::unknown;
    }
    constexpr Text lang = "java.lang.";
    const bool qualified = name.starts_with(lang);
    name.remove_prefix(qualified ? lang.size() : 0);
    static constexpr std::array constants{Text{"String"}, Text{"Integer"}, Text{"Character"},
                                          Text{"Short"},  Text{"Byte"},    Text{"Object"}};
    if (std::ranges::find(constants, name) == constants.end()) {
        return Type::enumeration;
    }
    // A simple `Integer` is java.lang's only when no type of the package, or one
    // imported, shadows it (`enum Integer { RED }`): one file cannot prove that.
    return qualified ? Type::constant : Type::unknown;
}

void JavaSwitches::declare(TSNode name, Type type, TSNode scope, std::uint32_t from, bool member) {
    if (kind(name) == "identifier" && !ts_node_is_null(scope)) {
        variables_.add(parse::node_text(name, source_), from, ts_node_end_byte(scope),
                       static_cast<std::uint32_t>(type) | (member ? kField : 0U));
    }
}

void JavaSwitches::pattern(TSNode name, Type type, TSNode root) {
    // Where the match is proven, as the compiler scopes it: an `if` with no `else`
    // ends it, and so does a `case` of another switch.
    if (const auto region = ts_node_is_null(name) ? Span{} : binding_region(root, name);
        kind(name) == "identifier" && !region.empty()) {
        variables_.add(parse::node_text(name, source_), region.begin, region.end,
                       static_cast<std::uint32_t>(type));
    }
}

void JavaSwitches::read_declarations(TSNode root) {
    read_ = true;
    parse::TreeCursor cursor(root);
    for (bool more = true; more;) {
        const auto node = cursor.node();
        const auto type = kind(node);
        const auto begin = ts_node_start_byte(node);
        if (type == "local_variable_declaration" || type == "field_declaration" ||
            type == "constant_declaration") {
            const auto scope = parse::parent_of(node);
            const bool member = type != "local_variable_declaration";
            for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
                if (const auto one = ts_node_named_child(node, i);
                    kind(one) == "variable_declarator") {
                    // A local is visible from its own declarator on, not from its
                    // statement's start: `int a = switch (n) { case MAX -> 1; }, MAX = 2;`.
                    declare(field(one, "name"), type_of(field(node, "type"), field(one, "value")),
                            scope, member ? ts_node_start_byte(scope) : ts_node_start_byte(one),
                            member);
                }
            }
        } else if (type == "formal_parameter") {
            const auto scope = parse::parent_of(parse::parent_of(node));
            declare(field(node, "name"), type_of(field(node, "type"), {}), scope,
                    ts_node_start_byte(scope));
        } else if (type == "enhanced_for_statement") {
            // In scope in the body alone: `for (int color : switch (color) {..})`.
            declare(field(node, "name"), type_of(field(node, "type"), {}), node,
                    ts_node_start_byte(field(node, "body")));
        } else if (type == "lambda_expression") {
            const auto parameters = field(node, "parameters");
            declare(parameters, Type::unknown, node, begin);
            for (std::uint32_t i = 0; kind(parameters) == "inferred_parameters" &&
                                      i < ts_node_named_child_count(parameters);
                 ++i) {
                declare(ts_node_named_child(parameters, i), Type::unknown, node, begin);
            }
        } else if (type == "instanceof_expression") {
            pattern(field(node, "name"), type_of(field(node, "right"), {}), root);
        } else if (type == "type_pattern" || type == "record_pattern_component") {
            const auto names = ts_node_named_child_count(node);
            if (names > 1) {
                pattern(ts_node_named_child(node, names - 1), Type::unknown, root);
            }
        }
        more = ts_tree_cursor_goto_first_child(cursor.get());
        while (!more && !ts_tree_cursor_goto_next_sibling(cursor.get())) {
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                variables_.index();
                return;
            }
        }
        more = true;
    }
}

std::optional<std::uint32_t> JavaSwitches::declared(TSNode name) {
    if (!read_) {
        read_declarations(ts_tree_root_node(name.tree));
    }
    std::optional<std::uint32_t> found;
    variables_.around(parse::node_text(name, source_), ts_node_start_byte(name),
                      [&](const auto& variable) {
                          found = variable.row;
                          return false;
                      });
    return found;
}

JavaSwitches::Type JavaSwitches::switched_over(TSNode selector) {
    const auto found = kind(selector) == "identifier" ? declared(selector) : std::nullopt;
    return found ? static_cast<Type>(*found & ~kField) : Type::unknown;
}

std::optional<Receiver> JavaSwitches::receiver(TSNode label) {
    auto around = parse::parent_of(label);
    if (kind(around) != "switch_label") {
        return std::nullopt;
    }
    while (!ts_node_is_null(around) && kind(around) != "switch_expression" &&
           kind(around) != "switch_statement") {
        around = parse::parent_of(around);
    }
    auto selector = ts_node_is_null(around) ? around : field(around, "condition");
    while (kind(selector) == "parenthesized_expression") {
        selector = ts_node_named_child(selector, 0);
    }
    switch (switched_over(selector)) {
    case Type::constant:
        if (const auto own = declared(label); own && (*own & kField) == 0) {
            return Receiver{.text = kLocal, .path = false};
        }
        return std::nullopt;
    case Type::enumeration:
        return Receiver{.text = parse::node_text(selector, source_), .path = false};
    case Type::unknown:
        break;
    }
    return Receiver{.text = kCaseLabel, .path = false};
}

} // namespace ulsp::analysis::extract::detail
