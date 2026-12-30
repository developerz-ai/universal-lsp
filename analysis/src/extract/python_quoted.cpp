#include "python_quoted.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "text_scan.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

using Text = std::string_view;

using parse::field;
using parse::type_of;

constexpr Text kQuotes = "\"'";

/// What an annotation is made of around the types in it: `Callable[[Till], None]`, `Till | None`.
bool of_a_type(Text kind) {
    constexpr std::array<Text, 11> kinds{
        "type",       "generic_type",    "type_parameter", "union_type", "constrained_type",
        "splat_type", "binary_operator", "subscript",      "list",       "parenthesized_expression",
        "tuple"};
    return std::ranges::find(kinds, kind) != kinds.end();
}

/// What has no annotation in it, wherever it stands: only statements have any.
bool of_values(Text kind) {
    constexpr std::array<Text, 9> kinds{"list",   "dictionary",    "set",    "tuple",
                                        "call",   "argument_list", "string", "concatenated_string",
                                        "comment"};
    return std::ranges::find(kinds, kind) != kinds.end();
}

/// Where the types end that `applied` has for arguments, `list[Till]` or `typing.List[Till]`: its
/// own end, but before the values of `Literal["asc"]` and `Annotated[Till, "text"]`.
std::uint32_t types_until(TSNode applied, Text source) {
    auto name = parse::node_text(ts_node_named_child(applied, 0), source);
    name = name.substr(name.rfind('.') + 1); // the whole of it where there is no dot
    if (name == "Literal") {
        return ts_node_start_byte(applied);
    }
    const auto first = type_of(applied) == "subscript"
                           ? field(applied, "subscript")
                           : ts_node_named_child(ts_node_named_child(applied, 1), 0);
    return name == "Annotated" && !ts_node_is_null(first) ? ts_node_end_byte(first)
                                                          : ts_node_end_byte(applied);
}

bool applied(Text kind) {
    return kind == "generic_type" || kind == "subscript";
}

/// Whether a string may begin at the quote `at` that is a type: behind `till:`, `->`, `[`, `,`, `|`
/// or a `(` that calls nothing, and no value of a `{"key": "value"}`. The tree says whether it
/// does.
bool may_begin(Text source, std::uint32_t at) {
    if (at == 0 || ident(source[at - 1]) || kQuotes.find(source[at - 1]) != Text::npos) {
        return false; // `r"`, or the end of one
    }
    const auto before = skip_back(source, at, space);
    const char last = before == 0 ? '\0' : source[before - 1];
    if (last == ':') {
        const auto name = skip_back(source, before - 1, space);
        return name != 0 && ident(source[name - 1]);
    }
    if (last == '(' || last == '>') {
        const char behind = before == 1 ? '\0' : source[before - 2];
        return last == '>' ? behind == '-'
                           : !ident(behind) && Text(")]").find(behind) == Text::npos;
    }
    return Text("[,|").find(last) != Text::npos;
}

} // namespace

std::span<const TSNode> PythonQuoted::read(TSNode root) {
    types_.clear();
    const auto text = source_.substr(0, ts_node_end_byte(root));
    const auto quote = [&](std::size_t from) {
        return static_cast<std::uint32_t>(std::min(text.find_first_of(kQuotes, from), text.size()));
    };
    parse::TreeCursor cursor(root);
    for (auto at = quote(ts_node_start_byte(root)); at < text.size();) {
        if (!may_begin(text, at)) {
            at = quote(at + 1);
            continue;
        }
        auto after = at + 1; // where to go on: what is known to have no type in it is passed over
        bool typed = false;
        ts_tree_cursor_reset(cursor.get(), root);
        while (ts_tree_cursor_goto_first_child_for_byte(cursor.get(), at) >= 0) {
            const auto node = cursor.node();
            const auto kind = type_of(node);
            const auto begin = ts_node_start_byte(node);
            if (begin > at) {
                break;
            }
            if (typed && kind == "string" && begin == at) {
                add(node);
            }
            typed = kind == "type" || (typed && of_a_type(kind));
            const bool value =
                typed ? applied(kind) && at >= types_until(node, text) : of_values(kind);
            if (value) {
                after = ts_node_end_byte(node);
                break;
            }
        }
        at = quote(after);
    }
    return types_;
}

void PythonQuoted::add(TSNode string) {
    std::vector<TSNode> strings{string}; // and those in it: `'list["Till"]'`
    while (!strings.empty()) {
        const auto each = strings.back();
        strings.pop_back();
        const auto type = read_.in(each);
        if (ts_node_is_null(type)) {
            continue;
        }
        if (ts_node_eq(each, string)) {
            const auto content = ts_node_named_child(string, 1);
            places_.push_back({ts_node_start_byte(content), ts_node_end_byte(content)});
        }
        types_.push_back(type);
        std::vector<TSNode> nodes{type};
        while (!nodes.empty()) {
            const auto node = nodes.back();
            nodes.pop_back();
            const auto end =
                applied(type_of(node)) ? types_until(node, source_) : ts_node_end_byte(node);
            for (const TSNode child : parse::named_children(node)) {
                const auto kind = type_of(child);
                if (ts_node_start_byte(child) >= end) {
                    break;
                }
                if (kind == "string") {
                    strings.push_back(child);
                } else if (of_a_type(kind)) {
                    nodes.push_back(child);
                }
            }
        }
    }
}

} // namespace ulsp::analysis::extract::detail
