#include "doc_comments.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <span>
#include <string>

namespace ulsp::analysis::extract::detail {
namespace {

bool blank(std::string_view text) {
    return text.find_first_not_of(" \t\r\n") == std::string_view::npos;
}

/// The line `at` is on, up to `at`.
std::string_view before_on_line(std::string_view source, std::uint32_t at) {
    const auto text = source.substr(0, at);
    return text.substr(text.rfind('\n') + 1); // npos + 1 is 0
}

/// How many lines `above` ends before `at`; 2 when there is more than space between.
std::ptrdiff_t lines_between(std::string_view source, std::uint32_t above, std::uint32_t at) {
    const auto between = source.substr(above, at - above);
    return blank(between) ? std::ranges::count(between, '\n') : 2;
}

/// Whether the grammar calls a node one of `parts`: `attribute_item`, `marker_annotation`.
bool is_any(TSNode node, std::span<const std::string_view> parts) {
    const std::string_view type = ts_node_type(node);
    return std::ranges::any_of(
        parts, [&](std::string_view part) { return type.find(part) != std::string_view::npos; });
}

constexpr std::array<std::string_view, 3> kAttributes{"attribute", "annotation", "decorator"};
/// What stands before the one thing a node wraps, on lines of its own.
constexpr std::array<std::string_view, 6> kHead{"attribute", "annotation", "decorator",
                                                "modifier",  "parameter",  "comment"};

/// What a comment is written with: `///`, `--`, `/**`.
std::string_view mark_of(std::string_view comment) {
    const auto end = std::ranges::find_if(comment, [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == ' ' || c == '\n' ||
               c == '\t' || c == '\r' || static_cast<unsigned char>(c) >= 0x80U;
    });
    return comment.substr(0, static_cast<std::size_t>(end - comment.begin()));
}

/// What tells one kind of comment from another: `//` from `///` and `//!`, `/*` from `/**`. Not
/// the `@` of Lua's `---@param`, which goes on with what a `---` began.
std::string_view leader_of(std::string_view comment) {
    auto end = std::min(comment.find_first_not_of(comment.substr(0, 1)), comment.size());
    end = std::min(comment.find_first_not_of('*', end), comment.size());
    return comment.substr(0, end + (comment.substr(end).starts_with('!') ? 1 : 0));
}

/// Doxygen's `///< Said of the member before`; not C#'s `///<summary>`.
bool says_it_of_the_one_before(std::string_view comment) {
    const auto mark = mark_of(comment);
    return mark.ends_with('<') && blank(comment.substr(mark.size(), 1));
}

/// `// -----`, `# === Section ===`, `//////////`: a line drawn, not said.
bool is_ruler(std::string_view line) {
    constexpr std::string_view drawn = "-=*~#_+/";
    constexpr std::size_t shortest = 3;
    auto text = line.substr(std::min(line.find_first_not_of(" \t"), line.size()));
    const auto mark = mark_of(text);
    if (!mark.empty() && drawn.find(mark.back()) != std::string_view::npos) {
        const auto rest = mark.find_last_not_of(mark.back());
        const auto last = rest == std::string_view::npos ? mark.size() : mark.size() - rest - 1;
        if (last >= 2 * shortest || (last >= shortest && last < mark.size())) {
            return true; // `##########`, `//----`; not `///`
        }
    }
    text.remove_prefix(mark.size());
    text.remove_prefix(std::min(text.find_first_not_of(" \t"), text.size()));
    const auto run = text.empty() || drawn.find(text.front()) == std::string_view::npos
                         ? 0
                         : std::min(text.find_first_not_of(text.front()), text.size());
    return run >= shortest && text.front() != '#'; // `/// ### Panics` is a heading
}

bool is_licence(std::string_view text) {
    std::string lower(text.substr(0, 1000));
    std::ranges::transform(lower, lower.begin(), [](char c) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    });
    return std::ranges::any_of(
        std::array{std::string_view("copyright"), std::string_view("spdx-"),
                   std::string_view("licensed"), std::string_view("all rights reserved"),
                   std::string_view("under the terms")},
        [&](std::string_view word) { return lower.find(word) != std::string::npos; });
}

/// One line for a tool: `# frozen_string_literal: true`, `# -*- coding: utf-8 -*-`.
bool is_setting(std::string_view text) {
    auto line = text.substr(mark_of(text).size());
    line.remove_prefix(std::min(line.find_first_not_of(' '), line.size()));
    const auto name = line.find(": ");
    return line.starts_with("-*-") ||
           (name != std::string_view::npos && line.find(' ') == name + 1 &&
            line.find_first_of(" \n", name + 2) == std::string_view::npos);
}

/// Line comments whose every line ends as a statement does, or only closes one.
bool is_code(std::string_view text) {
    std::size_t lines = 0;
    while (!text.empty()) {
        const auto end = std::min(text.find('\n'), text.size());
        const auto line = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        const auto last = line.find_last_not_of(" \t\r");
        if (last == std::string_view::npos) {
            continue;
        }
        const bool closes = line[last] == '}' && std::ranges::none_of(line, [](char c) {
                                return std::isalnum(static_cast<unsigned char>(c)) != 0;
                            });
        if (line[last] != ';' && line[last] != '{' && !closes) {
            return false;
        }
        ++lines;
    }
    return lines != 0;
}

/// Where a comment's text ends: some grammars count the line's end in.
std::uint32_t text_end(TSNode comment, std::string_view source) {
    auto end = ts_node_end_byte(comment);
    while (end > ts_node_start_byte(comment) &&
           (source[end - 1] == '\n' || source[end - 1] == '\r')) {
        --end;
    }
    return end;
}

/// Rust's `//!`, by the grammar's own word for it.
bool says_it_of_the_file(TSNode comment) {
    return std::ranges::any_of(parse::children(comment), [](TSNode child) {
        return std::string_view(ts_node_type(child)).starts_with("inner_doc");
    });
}

/// The block that ends right above `at`, among the siblings before it.
Span block_above(std::span<const TSNode> before, std::uint32_t at, std::string_view source,
                 const DocContext& context) {
    for (; !before.empty(); before = before.first(before.size() - 1)) {
        const TSNode above = before.back();
        const auto doc = context.attribute(above);
        if ((!doc && !is_attribute(above)) ||
            lines_between(source, text_end(above, source), at) > 1) {
            break;
        }
        if (doc && !doc->empty()) {
            return *doc;
        }
        at = ts_node_start_byte(above);
    }
    Span block;
    std::string_view leader;
    for (; !before.empty(); before = before.first(before.size() - 1)) {
        const TSNode comment = before.back();
        const Span span{ts_node_start_byte(comment), text_end(comment, source)};
        if (!is_comment(comment) || span.end > at || lines_between(source, span.end, at) != 1 ||
            !blank(before_on_line(source, span.begin))) {
            break;
        }
        const auto text = source.substr(span.begin, span.end - span.begin);
        const bool lines = text.find('\n') != std::string_view::npos;
        if (block.empty()) {
            if (says_it_of_the_file(comment) || says_it_of_the_one_before(text) ||
                (!lines && is_ruler(text))) {
                return {};
            }
            block = span;
            leader = leader_of(text);
            if (lines) {
                break; // one comment of several lines is all of it
            }
        } else if (lines || leader_of(text) != leader || is_ruler(text)) {
            break;
        } else {
            block.begin = span.begin;
        }
        at = span.begin;
    }
    return block;
}

/// Whether the line above `def` is, by its text, no end of a comment or an attribute: there is
/// none, it is blank, or it is code that goes on. So it is for most, and the tree is not asked.
bool nothing_above(std::string_view source, TSNode def) {
    constexpr std::size_t longest = 1000; // looked at of a line: a minified file is one line
    const auto start = ts_node_start_byte(def) - ts_node_start_point(def).column;
    if (start == 0) {
        return true;
    }
    auto above = source.substr(0, start - 1);
    above.remove_prefix(above.size() - std::min(above.size(), longest));
    const auto line = above.rfind('\n');
    if (line == std::string_view::npos && above.size() == longest) {
        return false;
    }
    above.remove_prefix(line + 1); // npos + 1 is 0
    const auto first = above.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) {
        return true;
    }
    return std::string_view(";,{").find(above[above.find_last_not_of(" \t\r")]) !=
               std::string_view::npos &&
           std::string_view("/*#-%;!").find(above[first]) == std::string_view::npos;
}

/// Whether `node` is all that `around` is there for: `export function`, `template <class T>
/// class`, a decorated definition. What holds several neither begins nor ends with each.
bool wraps(TSNode around, TSNode node, std::string_view source) {
    if (ts_node_start_byte(around) == ts_node_start_byte(node)) {
        return true;
    }
    const auto end = ts_node_end_byte(node);
    const auto rest = source.substr(end, std::max(ts_node_end_byte(around), end) - end);
    return rest.find_first_not_of(" \t\r\n;,") == std::string_view::npos &&
           (ts_node_start_point(around).row == ts_node_start_point(node).row ||
            std::ranges::all_of(parse::siblings_before(node),
                                [](TSNode before) { return is_any(before, kHead); }));
}

} // namespace

std::size_t first_text(std::string_view source) {
    const bool named = source.starts_with("#!") || source.starts_with("<?");
    const auto from = named ? std::min(source.find('\n'), source.size()) : 0;
    return std::min(source.find_first_not_of(" \t\r\n", from), source.size());
}

bool is_comment(TSNode node) {
    return std::string_view(ts_node_type(node)).find("comment") != std::string_view::npos;
}

bool is_attribute(TSNode node) {
    return is_any(node, kAttributes);
}

Span doc_above(TSNode def, std::string_view source, const DocContext& context) {
    constexpr int kDeepest = 5; // `export default` in a declaration in a statement
    if (nothing_above(source, def)) {
        return {};
    }
    Span block;
    TSNode node = def;
    for (int depth = 0; depth < kDeepest; ++depth) {
        block =
            block_above(parse::siblings_before(node), ts_node_start_byte(node), source, context);
        if (!block.empty()) {
            break;
        }
        const auto around = parse::parent_of(node);
        if (ts_node_is_null(around) || ts_node_is_null(parse::parent_of(around))) {
            return {};
        }
        const bool same = ts_node_start_byte(around) == ts_node_start_byte(node) &&
                          ts_node_end_byte(around) == ts_node_end_byte(node);
        if (!wraps(around, node, source) || (!same && context.other(around))) {
            return {};
        }
        node = around;
    }
    if (block.empty()) {
        return {};
    }
    const auto text = source.substr(block.begin, block.end - block.begin);
    if ((!text.starts_with("///") && is_code(text)) || // no one comments code out with that
        (block.begin <= context.first_text && (is_licence(text) || is_setting(text)))) {
        return {};
    }
    return block;
}

} // namespace ulsp::analysis::extract::detail
