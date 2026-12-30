#include "analysis/parse/quoted_types.hpp"

#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>
#include <stop_token>
#include <utility>

namespace ulsp::analysis::parse {
namespace {

constexpr std::string_view kBefore = "_:"; // of `_: Till | None`

/// What stands in the quotes of `string`; nothing where something else is to do to read it.
std::optional<TSNode> content_of(TSNode string, std::string_view source) {
    constexpr std::uint32_t longest = 4096; // bytes: no type, and each costs a parse
    if (ts_node_named_child_count(string) != 3) {
        return std::nullopt; // the quotes, and what is between them
    }
    const auto begin = ts_node_named_child(string, 0);
    const auto content = ts_node_named_child(string, 1);
    const auto quotes = node_text(begin, source);
    const bool plain = quotes.find_first_not_of("\"'") == std::string_view::npos; // no `r"`
    const auto size = ts_node_end_byte(content) - ts_node_start_byte(content);
    if (!plain || type_of(content) != "string_content" || ts_node_named_child_count(content) != 0 ||
        size > longest || ts_node_start_byte(content) < kBefore.size()) {
        return std::nullopt;
    }
    return content;
}

/// The type of the one statement `_: type` that `root` is; null where it is anything else.
TSNode annotation_in(TSNode root) {
    if (ts_node_has_error(root) || ts_node_named_child_count(root) != 1) {
        return {};
    }
    const auto statement = ts_node_named_child(root, 0);
    if (type_of(statement) != "expression_statement" || ts_node_named_child_count(statement) != 1) {
        return {};
    }
    const auto given = ts_node_named_child(statement, 0);
    if (type_of(given) != "assignment" || !ts_node_is_null(field(given, "right"))) {
        return {};
    }
    const auto type = field(given, "type");
    // `note: a sentence` would be a bound, as in `[T: Till]`.
    const bool bound =
        !ts_node_is_null(type) && type_of(ts_node_named_child(type, 0)) == "constrained_type";
    return bound ? TSNode{} : type;
}

/// What an annotation is made of around the types in it: `Callable[[Till], None]`, `Till | None`.
bool of_a_type(std::string_view kind) {
    constexpr std::array<std::string_view, 11> kinds{
        "type",       "generic_type",    "type_parameter", "union_type", "constrained_type",
        "splat_type", "binary_operator", "subscript",      "list",       "parenthesized_expression",
        "tuple"};
    return std::ranges::find(kinds, kind) != kinds.end();
}

} // namespace

std::uint32_t QuotedTypes::types_until(TSNode node, std::string_view source) {
    const auto kind = type_of(node);
    if (!of_a_type(kind)) {
        return ts_node_start_byte(node);
    }
    if (kind != "generic_type" && kind != "subscript") {
        return ts_node_end_byte(node);
    }
    auto name = node_text(ts_node_named_child(node, 0), source); // `list`, `typing.List`
    name = name.substr(name.rfind('.') + 1);                     // the whole where there is no dot
    if (name == "Literal") {
        return ts_node_start_byte(node);
    }
    const auto first = kind == "subscript" ? field(node, "subscript")
                                           : ts_node_named_child(ts_node_named_child(node, 1), 0);
    return name == "Annotated" && !ts_node_is_null(first) ? ts_node_end_byte(first)
                                                          : ts_node_end_byte(node);
}

bool QuotedTypes::expected(TSNode string, std::string_view source) {
    const auto at = ts_node_start_byte(string);
    bool typed = false;
    auto around = parent_of(string);
    for (; !ts_node_is_null(around) && of_a_type(type_of(around)); around = parent_of(around)) {
        if (at >= types_until(around, source)) {
            return false;
        }
        typed = typed || type_of(around) == "type";
    }
    // `type Kind = "Till"` is another name of a string, which nobody reads.
    return typed && type_of(around) != "type_alias_statement";
}

bool QuotedTypes::made(TSNode assignment, std::string_view source) {
    const auto name = node_text(field(assignment, "left"), source);
    const auto part_of_a_name = [](char c) {
        const auto byte = static_cast<unsigned char>(c);
        return byte >= 0x80 || c == '_' || std::isalnum(byte) != 0;
    };
    return type_of(field(assignment, "left")) == "identifier" && !name.empty() &&
           !part_of_a_name(name.front());
}

TSNode QuotedTypes::in(TSNode string) {
    const auto [at, fresh] = trees_.try_emplace(ts_node_start_byte(string));
    if (!fresh) {
        return at->second == nullptr ? TSNode{}
                                     : annotation_in(ts_tree_root_node(at->second.get()));
    }
    const auto content = content_of(string, source_);
    if (!content) {
        return {};
    }
    if (shown_.empty()) {
        shown_ = source_;
    }
    const auto begin = ts_node_start_byte(*content);
    const auto end = ts_node_end_byte(*content);
    const auto before = begin - static_cast<std::uint32_t>(kBefore.size());
    std::ranges::copy(kBefore, shown_.begin() + before);
    // The parser adds up what it has read, and never goes back: the content is at its place where
    // `_:` ends there. Behind a quote that begins its line there is no room for that, so it stands
    // on the line above.
    const auto point = ts_node_start_point(*content);
    const auto room = static_cast<std::uint32_t>(kBefore.size());
    const TSPoint ahead = point.column < room
                              ? TSPoint{.row = point.row - 1, .column = 0}
                              : TSPoint{.row = point.row, .column = point.column - room};
    const std::array ranges{
        TSRange{.start_point = ahead, .end_point = point, .start_byte = before, .end_byte = begin},
        TSRange{.start_point = point,
                .end_point = ts_node_end_point(*content),
                .start_byte = begin,
                .end_byte = end}};
    auto tree = parse({.language = ts_tree_language(string.tree),
                       .bytes = shown_,
                       .old_tree = nullptr,
                       .included_ranges = ranges},
                      std::stop_token{});
    if (!tree) {
        trees_.erase(at); // parse::TimeLimit, which whoever asked looks at
        return {};
    }
    const auto type = annotation_in(ts_tree_root_node(tree.value().get()));
    if (!ts_node_is_null(type)) {
        at->second = std::move(tree).value();
    }
    return type;
}

} // namespace ulsp::analysis::parse
