// Where a typed name is visible inside its function: `r Router` of a closure
// says nothing about the `r` outside it.
#include "bindings.hpp"

#include <algorithm>
#include <array>
#include <string_view>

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
                                 std::string_view{"func_literal"},
                                 std::string_view{"function_expression"},
                                 std::string_view{"function_type"},
                                 std::string_view{"lambda_expression"},
                                 std::string_view{"lambda_literal"},
                                 std::string_view{"statement_block"},
                                 std::string_view{"statements"}};
    return std::ranges::binary_search(kScopes, type);
}

bool has(std::string_view type, std::string_view word) {
    return type.find(word) != std::string_view::npos;
}

// The innermost block or closure between `outer` and `name` that declares it;
// empty when there is none, or when `name` is only assigned there: in
// `let app; before(() => { app = new App() })` the outer `app` has the type.
Span declared_in(TSNode outer, TSNode name) {
    Span region;
    bool declared = false;
    for (auto node = outer; !ts_node_is_null(node) && !ts_node_eq(node, name);
         node = ts_node_child_with_descendant(node, name)) {
        const std::string_view type = ts_node_type(node);
        if (scope_node(type)) {
            region = {ts_node_start_byte(node), ts_node_end_byte(node)};
            declared = type == "enhanced_for_statement"; // Java's `for (Repo r : all)`
        } else if (has(type, "assignment")) {
            declared = false;
        } else if (has(type, "declar") || has(type, "parameter") || type == "let_condition") {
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
    for (std::uint32_t i = 0; i < made_by.size(); ++i) {
        const auto name = refs[made_by[i]];
        const auto outer = b.scope[i] == kNone ? ts_tree_root_node(name.tree) : defs[b.scope[i]];
        const auto region = declared_in(outer, name);
        if (region.empty()) {
            continue;
        }
        b.region.resize(b.size()); // absent for a file that has none
        b.region[i] = region;
        declared.push_back(i);
    }
    // `let r = new Repo(); r = new Cache();`: the assignment is to the
    // innermost `r` around it, and types only that one.
    for (std::uint32_t i = 0; i < made_by.size() && !declared.empty(); ++i) {
        if (!b.region[i].empty()) {
            continue;
        }
        const auto at = ts_node_start_byte(refs[made_by[i]]);
        for (const auto d : declared) {
            const auto around = b.region[d];
            const bool same = f.str(b.name[d]) == f.str(b.name[i]) && b.scope[d] == b.scope[i];
            if (same && around.begin <= at && at < around.end &&
                (b.region[i].empty() ||
                 around.end - around.begin < b.region[i].end - b.region[i].begin)) {
                b.region[i] = around;
            }
        }
    }
}

} // namespace ulsp::analysis::extract::detail
