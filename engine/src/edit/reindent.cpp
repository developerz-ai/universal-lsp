#include "edit/reindent.hpp"

#include "analysis/parse/parser_pool.hpp"
#include "analysis/parse/ts_handles.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace ulsp::edit {
namespace {

/// A string of a text, the outermost where one stands in another.
struct String {
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
    /// A statement by itself: nobody uses its value but who reads the doc, without its margin.
    bool doc = false;
};

/// By where they begin.
std::vector<String> strings_of(const TSTree* tree) {
    std::vector<String> out;
    std::vector<bool> statements{false}; // of what the cursor is in: whether that is one
    analysis::parse::TreeCursor cursor(ts_tree_root_node(tree));
    for (;;) {
        const TSNode node = cursor.node();
        const std::string_view type = ts_node_type(node);
        const bool string = type.find("string") != std::string_view::npos;
        if (string) {
            out.push_back({ts_node_start_byte(node), ts_node_end_byte(node), statements.back()});
        } else if (ts_tree_cursor_goto_first_child(cursor.get())) {
            statements.push_back(type == "expression_statement");
            continue;
        }
        while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                return out;
            }
            statements.pop_back();
        }
    }
}

} // namespace

bool indentation_nests(std::string_view language) {
    return language == "python" || language == "gdscript" || language == "yaml";
}

std::string_view indentation(std::string_view text, std::size_t at) {
    const auto line = text.substr(0, at).rfind('\n') + 1; // npos + 1 is 0
    const auto end = std::min(text.find_first_not_of(" \t", line), text.size());
    return text.substr(line, end - line);
}

std::optional<std::string> reindented(const analysis::parse::Language& language,
                                      std::string_view text, std::string_view indent, bool begun,
                                      const std::stop_token& stop) {
    constexpr std::string_view blanks = " \t\r\n";
    const auto first = text.find_first_not_of(blanks);
    const auto tree = analysis::parse::parse({language.ts_language(), text, nullptr, {}}, stop);
    if (first == std::string_view::npos || !tree) {
        return std::nullopt;
    }
    const auto own = indentation(text, first);
    const auto strings = strings_of(tree.value().get());
    auto string = strings.begin(); // the first that ends behind the line
    std::string out;
    for (std::size_t at = 0; at < text.size();) {
        const auto line = text.substr(at, std::min(text.find('\n', at), text.size() - 1) + 1 - at);
        while (string != strings.end() && string->end <= at) {
            ++string;
        }
        const bool inside = string != strings.end() && string->begin < at;
        const bool blank = line.find_first_not_of(blanks) == std::string_view::npos;
        const bool begins_so = line.starts_with(own);
        if (blank || (inside && (!string->doc || !begins_so))) {
            out += line;
        } else if (!begins_so) {
            return std::nullopt;
        } else {
            out += at == 0 && begun ? std::string_view() : indent;
            out += line.substr(own.size());
        }
        at += line.size();
    }
    return out;
}

} // namespace ulsp::edit
