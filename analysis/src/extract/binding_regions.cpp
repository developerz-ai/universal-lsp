// Where a typed name is visible inside its function: `r Router` of a closure
// says nothing about the `r` outside it.
#include "bindings.hpp"

#include <algorithm>
#include <array>
#include <string_view>
#include <tuple>

namespace ulsp::analysis::extract::detail {
namespace {

// Closures and blocks, by the names the grammars give them.
bool scope_node(std::string_view type) {
    constexpr std::array kScopes{std::string_view{"anonymous_function"},
                                 std::string_view{"anonymous_function_expression"},
                                 std::string_view{"anonymous_method_expression"},
                                 std::string_view{"arrow_function"},
                                 std::string_view{"block"},
                                 std::string_view{"closure_expression"},
                                 std::string_view{"compound_statement"},
                                 std::string_view{"enhanced_for_statement"},
                                 std::string_view{"for_statement"},
                                 std::string_view{"func_literal"},
                                 std::string_view{"function_expression"},
                                 std::string_view{"function_type"},
                                 std::string_view{"generator_function"},
                                 std::string_view{"lambda_expression"},
                                 std::string_view{"lambda_literal"},
                                 std::string_view{"statement_block"},
                                 std::string_view{"statements"},
                                 std::string_view{"switch_block_statement_group"},
                                 std::string_view{"switch_rule"}};
    return std::ranges::binary_search(kScopes, type);
}

bool has(std::string_view type, std::string_view word) {
    return type.find(word) != std::string_view::npos;
}

Span bytes_of(TSNode node) {
    return {ts_node_start_byte(node), ts_node_end_byte(node)};
}

TSNode field(TSNode node, std::string_view name) {
    return ts_node_child_by_field_name(node, name.data(), static_cast<std::uint32_t>(name.size()));
}

// `var r`, JavaScript's: the whole function has it. C#'s `var` is a node of
// another type.
bool function_wide(TSNode node, std::string_view type) {
    return type == "variable_declaration" &&
           std::string_view(ts_node_type(ts_node_child(node, 0))) == "var";
}

// The condition of a choice and what it runs when that holds.
Span where_true(TSNode choice) {
    const auto condition = field(choice, "condition");
    const auto then = field(choice, "consequence");
    return ts_node_is_null(condition) || ts_node_is_null(then)
               ? Span{}
               : Span{ts_node_start_byte(condition), ts_node_end_byte(then)};
}

// The innermost block or closure between `outer` and `name` that declares it;
// empty when there is none, or when `name` is only assigned there: in
// `let app; before(() => { app = new App() })` the outer `app` has the type.
Span declared_in(TSNode outer, TSNode name) {
    Span region;
    Span closure;
    Span matched;   // Java's `if (o instanceof Repo r) { <here> }`
    TSNode tried{}; // the body of Java's `try (Repo r = open()) { }`
    bool declared = false;
    for (auto node = outer; !ts_node_is_null(node) && !ts_node_eq(node, name);
         node = ts_node_child_with_descendant(node, name)) {
        const std::string_view type = ts_node_type(node);
        if (scope_node(type)) {
            region = bytes_of(node);
            closure = has(type, "function") ? region : closure;
            matched = {};
            declared = type == "enhanced_for_statement"; // Java's `for (Repo r : all)`
        } else if (has(type, "assignment")) {
            declared = false;
        } else if (type == "try_with_resources_statement") {
            tried = field(node, "body");
        } else if (type == "resource" && !ts_node_is_null(tried)) {
            region = {ts_node_start_byte(node), ts_node_end_byte(tried)};
            declared = true;
        } else if (type == "if_statement" || type == "ternary_expression") {
            matched = where_true(node);
        } else if (type == "unary_expression") {
            matched = {}; // `if (!(o instanceof Repo r)) return;`: what follows has it
        } else if (type == "instanceof_expression") {
            region = matched.empty() ? region : matched;
            declared = true;
        } else if (function_wide(node, type)) {
            region = closure;
            declared = true;
        } else if (has(type, "declar") || has(type, "parameter") || type == "let_condition" ||
                   type == "switch_label") {
            declared = true;
        }
    }
    return declared ? region : Span{};
}

} // namespace

void limit_bindings(FileFacts& f, std::span<const TSNode> defs, std::span<const TSNode> refs,
                    std::span<const std::uint32_t> made_by) {
    auto& b = f.bindings;
    std::vector<std::uint32_t> declared; // rows with a region
    std::vector<std::uint32_t> assigned; // and the others
    for (std::uint32_t i = 0; i < made_by.size(); ++i) {
        const auto name = refs[made_by[i]];
        const auto outer = b.scope[i] == kNone ? ts_tree_root_node(name.tree) : defs[b.scope[i]];
        const auto region = declared_in(outer, name);
        (region.empty() ? assigned : declared).push_back(i);
        if (!region.empty()) {
            b.region.resize(b.size()); // absent for a file that has none
            b.region[i] = region;
        }
    }
    if (declared.empty()) {
        return;
    }
    // `let r = new Repo(); r = new Cache();`: the assignment is to the
    // innermost `r` around it, and types only that one. Each `r` of a function
    // is swept once: its regions nest, so the open ones are a stack.
    const auto same = [&](std::uint32_t x, std::uint32_t y) {
        return b.scope[x] == b.scope[y] && b.name[x].offset == b.name[y].offset;
    };
    const auto starts = [&](std::uint32_t i) {
        return std::tuple(b.scope[i], b.name[i].offset, b.region[i].begin, ~b.region[i].end);
    };
    const auto stands = [&](std::uint32_t i) {
        return std::tuple(b.scope[i], b.name[i].offset, ts_node_start_byte(refs[made_by[i]]),
                          ~std::uint32_t{0});
    };
    std::ranges::sort(declared, {}, starts);
    std::ranges::sort(assigned, {}, stands);
    std::vector<std::uint32_t> open;
    auto next = declared.begin();
    for (const auto i : assigned) {
        const auto at = ts_node_start_byte(refs[made_by[i]]);
        const auto close_until = [&](std::uint32_t row, std::uint32_t offset) {
            while (!open.empty() &&
                   (!same(open.back(), row) || b.region[open.back()].end <= offset)) {
                open.pop_back();
            }
        };
        for (; next != declared.end() && starts(*next) <= stands(i); ++next) {
            close_until(*next, b.region[*next].begin);
            open.push_back(*next);
        }
        close_until(i, at);
        if (!open.empty()) {
            b.region[i] = b.region[open.back()];
        }
    }
}

} // namespace ulsp::analysis::extract::detail
