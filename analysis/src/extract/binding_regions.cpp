// Where a typed name is visible inside its function: `r Router` of a closure
// says nothing about the `r` outside it.
#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "bindings.hpp"

#include <algorithm>
#include <array>
#include <string_view>
#include <tuple>
#include <utility>

namespace ulsp::analysis::extract::detail {
namespace {

// Closures and blocks, by the names the grammars give them.
bool scope_node(std::string_view type) {
    constexpr std::array kScopes{std::string_view{"anonymous_function"},
                                 std::string_view{"anonymous_function_expression"},
                                 std::string_view{"anonymous_method_expression"},
                                 std::string_view{"arrow_function"},
                                 std::string_view{"block"},
                                 std::string_view{"catch_block"},
                                 std::string_view{"catch_clause"},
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

/// Where a name is declared, and where it may be the name or another one of it.
struct Declared {
    Span region;
    Span unknown;
};

// A statement nothing follows: `return false;`, or a block that ends so.
bool jumps(TSNode statement) {
    auto last = statement;
    if (std::string_view(ts_node_type(statement)) == "block") {
        for (const TSNode child : parse::named_children(statement)) {
            last = ts_node_is_extra(child) ? last : child;
        }
    }
    const std::string_view type = ts_node_type(last);
    return type == "return_statement" || type == "throw_statement" || type == "break_statement" ||
           type == "continue_statement";
}

bool in_block(TSNode statement) {
    const std::string_view type = ts_node_type(parse::parent_of(statement));
    return type == "block" || type == "constructor_body" || type == "switch_block_statement_group";
}

// Java's `o instanceof Repo r`: `r` is declared where the match is proven, by
// the shape of the condition alone, and unknown wherever else it may be: there
// a field `r` may be meant. `block`: the scope around.
Declared pattern_regions(TSNode instance, Span block) {
    const auto begin = ts_node_start_byte(instance);
    bool when_true = true; // the condition read so far implies the match, when it holds
    bool when_false = false;
    bool direct = true;
    Span proven = bytes_of(instance);
    auto node = instance;
    auto up = parse::parent_of(node);
    for (; !ts_node_is_null(up); node = up, up = parse::parent_of(up)) {
        const std::string_view type = ts_node_type(up);
        const auto sign = field(up, "operator");
        const std::string_view op = ts_node_is_null(sign) ? "" : ts_node_type(sign);
        if (type == "unary_expression" && op == "!") {
            std::swap(when_true, when_false);
            direct = false;
        } else if (type == "binary_expression" && (op == "&&" || op == "||")) {
            (op == "&&" ? when_false : when_true) = false;
            direct = direct && op == "&&";
        } else if (type != "parenthesized_expression") {
            break;
        }
        proven.end = direct ? ts_node_end_byte(up) : proven.end;
    }
    const std::string_view type = ts_node_is_null(up) ? "" : ts_node_type(up);
    const bool branches = type == "if_statement" || type == "ternary_expression";
    const auto then = ts_node_is_null(up) ? up : field(up, branches ? "consequence" : "body");
    if (ts_node_is_null(then) || ts_node_start_byte(then) < begin ||
        !ts_node_eq(field(up, "condition"), node)) {
        // No choice. Nothing follows `return o instanceof Repo r && r.ok();`.
        return {proven, type == "return_statement" ? Span{} : Span{begin, block.end}};
    }
    const Span after{ts_node_end_byte(up), block.end};
    if (when_true) {
        const bool otherwise = type == "if_statement" && !ts_node_is_null(field(up, "alternative"));
        return {{begin, ts_node_end_byte(then)}, otherwise ? after : Span{}};
    }
    if (!when_false) {
        return {proven, {begin, ts_node_end_byte(node)}};
    }
    // `if (!(o instanceof Repo r)) return;`: what follows in its block has `r`,
    // and so does an `else` (or a ternary's `:`), the branch where it failed.
    const bool guards = type == "if_statement" && jumps(then) && in_block(up);
    const auto otherwise = field(up, "alternative");
    if (ts_node_is_null(otherwise)) {
        return {guards ? after : Span{}, {begin, block.end}};
    }
    return {{ts_node_start_byte(otherwise), guards ? block.end : ts_node_end_byte(otherwise)},
            {begin, block.end}};
}

// The innermost block or closure between `outer` and `name` that declares it;
// empty when there is none, or when `name` is only assigned there: in
// `let app; before(() => { app = new App() })` the outer `app` has the type.
Declared declared_in(TSNode outer, TSNode name) {
    if (ts_node_start_byte(name) == ts_node_end_byte(name)) {
        return {}; // left out in the text; the walk down to it would call itself per level
    }
    Span region;
    Span closure;
    TSNode tried{}; // the body of Java's `try (Repo r = open()) { }`
    bool declared = false;
    for (auto node = outer; !ts_node_is_null(node) && !ts_node_eq(node, name);
         node = ts_node_child_with_descendant(node, name)) {
        const std::string_view type = ts_node_type(node);
        if (scope_node(type)) {
            region = bytes_of(node);
            closure = has(type, "function") ? region : closure;
            // Java's `for (Repo r : all)`, Kotlin's `catch (e: Failure)`.
            declared = type == "enhanced_for_statement" || type == "catch_block";
        } else if (has(type, "assignment")) {
            declared = false;
        } else if (type == "try_with_resources_statement") {
            tried = field(node, "body");
        } else if (type == "resource" && !ts_node_is_null(tried)) {
            region = {ts_node_start_byte(node), ts_node_end_byte(tried)};
            declared = true;
        } else if (type == "instanceof_expression") {
            return pattern_regions(node, region.empty() ? bytes_of(outer) : region);
        } else if (function_wide(node, type)) {
            region = closure;
            declared = true;
        } else if (has(type, "declar") || has(type, "parameter") || type == "let_condition" ||
                   type == "switch_label") {
            declared = true;
        }
    }
    return {declared ? region : Span{}, {}};
}

} // namespace

Span binding_region(TSNode outer, TSNode name) {
    return declared_in(outer, name).region;
}

void limit_bindings(FileFacts& f, std::span<const TSNode> defs, std::span<const TSNode> refs,
                    std::span<const std::uint32_t> made_by) {
    auto& b = f.bindings;
    std::vector<std::uint32_t> declared; // rows with a region
    std::vector<std::uint32_t> assigned; // and the others
    std::vector<Span> regions;
    std::vector<std::pair<std::uint32_t, Span>> hidden; // a row, and where its name has no type
    for (std::uint32_t i = 0; i < made_by.size(); ++i) {
        const auto name = refs[made_by[i]];
        const auto outer = b.scope[i] == kNone ? ts_tree_root_node(name.tree) : defs[b.scope[i]];
        auto [region, unknown] = declared_in(outer, name);
        if (region.empty() && !unknown.empty()) {
            std::swap(region, unknown);
            b.type[i] = {}; // hides the name around it and types nothing
        }
        if (region.empty() && !f.snippets.empty()) { // of no variable around the string it is in
            region = f.quote_around(ts_node_start_byte(name));
        }
        (region.empty() ? assigned : declared).push_back(i);
        regions.push_back(region);
        if (!unknown.empty()) {
            hidden.push_back({i, unknown});
        }
    }
    if (declared.empty()) {
        return; // and no regions: absent for a file that has none
    }
    for (const auto& [row, unknown] : hidden) {
        b.name.push_back(b.name[row]);
        b.type.emplace_back();
        b.scope.push_back(b.scope[row]);
        regions.push_back(unknown);
    }
    b.region = std::move(regions);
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
