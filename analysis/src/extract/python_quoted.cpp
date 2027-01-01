#include "python_quoted.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "text_scan.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

using Text = std::string_view;

using parse::type_of;

constexpr Text kQuotes = "\"'";

/// What has no annotation in it, wherever it stands: only statements have any.
bool of_values(Text kind) {
    constexpr std::array<Text, 9> kinds{"list",   "dictionary",    "set",    "tuple",
                                        "call",   "argument_list", "string", "concatenated_string",
                                        "comment"};
    return std::ranges::find(kinds, kind) != kinds.end();
}

/// Whether a string may begin at the quote `at` that is a type: behind `till:`, `(till):`, `->`,
/// `[`, `,`, `|` or a `(` that calls nothing, maybe with a comment between, and no value of a
/// `{"key": "value"}`. The tree says whether it does.
bool may_begin(Text source, std::uint32_t at) {
    if (at == 0 || ident(source[at - 1]) || kQuotes.find(source[at - 1]) != Text::npos) {
        return false; // `r"`, or the end of one
    }
    const auto before = skip_back(source, at, python_space);
    if (source.substr(before, at - before).find('\n') != Text::npos) {
        const auto above = source.substr(0, before);
        const auto line = above.rfind('\n');
        if (above.substr(line == Text::npos ? 0 : line).find('#') != Text::npos) {
            return true;
        }
    }
    const char last = before == 0 ? '\0' : source[before - 1];
    if (python_space(last)) {
        return true; // as far as this looks
    }
    if (last == ':') {
        const auto name = skip_back(source, before - 1, python_space);
        return name != 0 &&
               (ident(source[name - 1]) || Text(")]").find(source[name - 1]) != Text::npos);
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
    read_.enter(root);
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
            const bool inside = typed || kind == "type";
            if (inside && kind == "string" && begin == at) {
                add(node);
            }
            typed = inside && at < read_.types_until(node);
            if (!typed && (inside || of_values(kind))) {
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
        // Each with where the types end in all that is around it: behind the first argument of
        // `Annotated[Till, "text"]` there are none, however deep.
        std::vector<std::pair<TSNode, std::uint32_t>> nodes{{type, ts_node_end_byte(type)}};
        while (!nodes.empty()) {
            const auto [node, around] = nodes.back();
            nodes.pop_back();
            const auto end = std::min(around, read_.types_until(node));
            for (const TSNode child : parse::named_children(node)) {
                if (ts_node_start_byte(child) >= end) {
                    break;
                }
                if (type_of(child) == "string") {
                    strings.push_back(child);
                } else {
                    nodes.emplace_back(child, end);
                }
            }
        }
    }
}

} // namespace ulsp::analysis::extract::detail
