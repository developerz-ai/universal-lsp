#include "analysis/parse/quoted_types.hpp"

#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/query_runner.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <optional>
#include <stop_token>
#include <utility>

namespace ulsp::analysis::parse {
namespace {

constexpr std::string_view kBefore = "_:"; // of `_: Till | None`
constexpr std::string_view kLiteral = "Literal";
constexpr std::string_view kAnnotated = "Annotated";

bool part_of_a_name(char c) {
    const auto byte = static_cast<unsigned char>(c);
    return byte >= 0x80 || c == '_' || std::isalnum(byte) != 0;
}

/// The function or class around `import`, in which alone the names of that are known; null where
/// there is none.
TSNode scope_of(TSNode import) {
    auto around = parent_of(import);
    while (!ts_node_is_null(around) && type_of(around) != "function_definition" &&
           type_of(around) != "class_definition") {
        around = parent_of(around);
    }
    return around;
}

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

void QuotedTypes::enter(TSNode root) {
    root_ = root;
    renamed_.reset();
}

/// By the imports of the tree: a comment or a text may have `Literal as L` too.
std::vector<QuotedTypes::Renamed> QuotedTypes::renamed_in(TSNode root) const {
    std::vector<Renamed> out;
    if (ts_node_is_null(root)) {
        return out;
    }
    const auto text = source_.substr(0, ts_node_end_byte(root));
    for (const auto what : {kLiteral, kAnnotated}) {
        for (auto at = text.find(what, ts_node_start_byte(root)); at != std::string_view::npos;
             at = text.find(what, at + what.size())) {
            const auto begin = static_cast<std::uint32_t>(at);
            const auto name = ts_node_named_descendant_for_byte_range(
                root, begin, begin + static_cast<std::uint32_t>(what.size()));
            const auto renames = parent_of(parent_of(name)); // `Literal` is a path of one name
            const auto import = parent_of(renames);
            if (type_of(renames) != "aliased_import" ||
                type_of(import) != "import_from_statement" ||
                node_text(field(renames, "name"), source_) != what) {
                continue;
            }
            const auto scope = scope_of(import);
            const auto in = ts_node_is_null(scope) ? root : scope;
            out.push_back({.name = node_text(field(renames, "alias"), source_),
                           .what = what,
                           .begin = ts_node_start_byte(in),
                           .end = ts_node_end_byte(in)});
        }
    }
    return out;
}

std::string_view QuotedTypes::meant(TSNode name) {
    const auto written = node_text(name, source_);
    if (written == kLiteral || written == kAnnotated) {
        return written;
    }
    if (!renamed_) {
        renamed_ = renamed_in(root_);
    }
    const auto at = ts_node_start_byte(name);
    const auto found = std::ranges::find_if(*renamed_, [&](const Renamed& each) {
        return each.name == written && each.begin <= at && at < each.end;
    });
    return found == renamed_->end() ? written : found->what;
}

std::uint32_t QuotedTypes::types_until(TSNode node) {
    const auto kind = type_of(node);
    if (!of_a_type(kind)) {
        return ts_node_start_byte(node);
    }
    if (kind != "generic_type" && kind != "subscript") {
        return ts_node_end_byte(node);
    }
    const auto written = ts_node_named_child(node, 0);
    const auto name = type_of(written) == "attribute" // `typing.List`
                          ? node_text(field(written, "attribute"), source_)
                          : meant(written);
    if (name == kLiteral) {
        return ts_node_start_byte(node);
    }
    const auto first = kind == "subscript" ? field(node, "subscript")
                                           : ts_node_named_child(ts_node_named_child(node, 1), 0);
    return name == kAnnotated && !ts_node_is_null(first) ? ts_node_end_byte(first)
                                                         : ts_node_end_byte(node);
}

bool QuotedTypes::expected(TSNode string) {
    const auto at = ts_node_start_byte(string);
    bool typed = false;
    auto begin = at; // of the whole type
    auto around = parent_of(string);
    for (; !ts_node_is_null(around) && of_a_type(type_of(around)); around = parent_of(around)) {
        if (at >= types_until(around)) {
            return false;
        }
        typed = typed || type_of(around) == "type";
        begin = ts_node_start_byte(around);
    }
    // `type Kind = "Till"` is another name of a string, which nobody reads; `list["Till"]` there
    // has a type.
    return typed && (begin != at || type_of(around) != "type_alias_statement");
}

bool QuotedTypes::made(TSNode assignment, std::string_view source) {
    const auto name = node_text(field(assignment, "left"), source);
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
