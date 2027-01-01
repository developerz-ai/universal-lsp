// The type parameters of the declarations around a place, as the grammars have them: what a query
// of the scopes tells is TypeScript's alone.
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "index/name_syntax.hpp"

#include <algorithm>
#include <array>
#include <utility>
#include <vector>

namespace ulsp::indexer {

using analysis::extract::Span;
using analysis::parse::node_text;
using analysis::parse::parent_of;
using analysis::parse::type_of;

namespace {

/// Whether `node` has the type parameters of the declaration `of`; the last is Python's, whose
/// grammar calls what `list[T]` is given the same.
bool is_list(TSNode node, TSNode of) {
    constexpr std::array<std::string_view, 4> lists{"type_parameters", "type_parameter_list",
                                                    "template_parameter_list", "type_parameter"};
    return std::ranges::find(lists, type_of(node)) != lists.end() && type_of(of) != "generic_type";
}

/// Whether a parameter of C++ is a value, `Till N`: a variable (NameSyntax::in_sight), whose type
/// stands first.
bool is_value(std::string_view type) {
    return type == "parameter_declaration" || type == "optional_parameter_declaration" ||
           type == "variadic_parameter_declaration";
}

/// Where a parameter of `list` is that is called `name`: what stands first in one, `T` of
/// `T extends Till`, `class T` and `in T : Till`, and `K` and `V` of Go's `K, V any`. The list in
/// `template <class U> class T` is that of `T`, and nobody else sees `U`.
std::optional<std::uint32_t> declared_in(TSNode list, std::string_view name,
                                         std::string_view text) {
    std::vector<TSNode> open{list};
    while (!open.empty()) {
        const TSNode of = open.back();
        open.pop_back();
        bool first = true;
        for (const TSNode child : analysis::parse::children(of)) {
            const auto type = type_of(child);
            if (type == ",") {
                first = true;
            } else if (type == "template_parameter_list" || is_value(type)) {
                continue;
            } else if (first && ts_node_is_named(child) && type.ends_with("identifier")) {
                if (node_text(child, text) == name) {
                    return ts_node_start_byte(child);
                }
                first = false;
            } else if (first &&
                       (type == "type" || (type.find("parameter") != std::string_view::npos &&
                                           !type.ends_with("modifiers")))) {
                open.push_back(child);
                first = false;
            }
        }
    }
    return std::nullopt;
}

/// The same of `func (b Box[T]) Put()` of Go, whose receiver names them anew.
std::optional<std::uint32_t> declared_by_receiver(TSNode method, std::string_view name,
                                                  std::string_view text) {
    const TSNode receiver = analysis::parse::field(method, "receiver");
    if (type_of(method) != "method_declaration" || ts_node_is_null(receiver)) {
        return std::nullopt;
    }
    std::vector<std::pair<TSNode, bool>> open{{receiver, false}}; // and whether it is in brackets
    while (!open.empty()) {
        const auto [of, given] = open.back();
        open.pop_back();
        for (const TSNode child : analysis::parse::named_children(of)) {
            const auto type = type_of(child);
            if (given && type.ends_with("identifier") && node_text(child, text) == name) {
                return ts_node_start_byte(child);
            }
            open.emplace_back(child, given || type == "type_arguments");
        }
    }
    return std::nullopt;
}

} // namespace

std::optional<InSight> NameSyntax::type_parameter(std::string_view name, std::uint32_t at) {
    const Tree* tree = covering(at);
    if (tree == nullptr || !tree->tree) {
        return std::nullopt;
    }
    TSNode node =
        ts_node_descendant_for_byte_range(ts_tree_root_node(tree->tree.get()), at, at + 1);
    for (TSNode up = parent_of(node); !ts_node_is_null(up); node = up, up = parent_of(up)) {
        const Span whole{ts_node_start_byte(node), ts_node_end_byte(node)};
        for (const TSNode child : analysis::parse::named_children(node)) {
            const auto found = is_list(child, node) ? declared_in(child, name, text_)
                                                    : std::optional<std::uint32_t>{};
            if (found) {
                return InSight{*found, whole};
            }
        }
        const auto found = tree->language->id() == "go" ? declared_by_receiver(node, name, text_)
                                                        : std::optional<std::uint32_t>{};
        if (found) {
            return InSight{*found, whole};
        }
    }
    return std::nullopt;
}

bool NameSyntax::in_block(std::uint32_t at) {
    const Tree* tree = covering(at);
    if (tree == nullptr || !tree->tree) {
        return false;
    }
    const auto language = tree->language->id();
    TSNode node =
        ts_node_descendant_for_byte_range(ts_tree_root_node(tree->tree.get()), at, at + 1);
    for (; !ts_node_is_null(node); node = parent_of(node)) {
        const auto type = type_of(node);
        if ((language == "kotlin" && type == "lambda_literal") ||
            (language == "ruby" && (type == "block" || type == "do_block"))) {
            return true;
        }
    }
    return false;
}

} // namespace ulsp::indexer
