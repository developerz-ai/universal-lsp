#include "analysis/parse/rooted_patterns.hpp"

#include "analysis/parse/parser_pool.hpp"
#include "query_scanner.hpp"

#include <cstddef>

namespace ulsp::analysis::parse {
namespace {

using detail::is_space;
using detail::Scanner;

/// `text` opens a node of `root_type`: `(program` and then not more of a name.
bool opens(std::string_view text, std::string_view root_type) {
    if (!text.starts_with('(')) {
        return false;
    }
    std::size_t at = 1;
    while (at < text.size() && is_space(text[at])) {
        ++at;
    }
    const auto after = at + root_type.size();
    return text.substr(at).starts_with(root_type) && after < text.size() &&
           (is_space(text[after]) || text[after] == '(' || text[after] == ')' ||
            text[after] == '[');
}

/// Nothing but `@captures` from here on: no quantifier, no further node.
bool only_captures(Scanner& scanner) {
    while (scanner.skip_trivia()) {
        if (!scanner.skip_capture()) {
            return false;
        }
    }
    return true;
}

/// A match of `pattern` has a node of `root_type` as its first node, always:
/// `(program ...)`, or that in a group with captures and predicates and
/// nothing else, `((program ...) @x (#eq? @x "y"))`. Not `((program)? (use))`
/// or `(program ...)?`: without the optional root the rest still matches,
/// anywhere, and a run kept at the root's depth would lose it.
bool starts_at(std::string_view pattern, std::string_view root_type) {
    Scanner scanner(pattern);
    if (opens(pattern, root_type)) {
        return scanner.skip_group() && only_captures(scanner);
    }
    scanner.skip(1);
    if (!pattern.starts_with('(') || !scanner.skip_trivia() || !opens(scanner.rest(), root_type) ||
        !scanner.skip_group()) {
        return false;
    }
    while (scanner.skip_trivia()) {
        const auto rest = scanner.rest();
        if (rest.starts_with(')')) {
            scanner.skip(1);
            return only_captures(scanner);
        }
        if (!(rest.starts_with("(#") ? scanner.skip_group() : scanner.skip_capture())) {
            return false; // a quantifier on the root, or a node beside it
        }
    }
    return false;
}

} // namespace

std::string root_node_type(const TSLanguage* language) {
    const auto tree =
        parse({.language = language, .bytes = {}, .old_tree = nullptr, .included_ranges = {}}, {});
    const TSNode root = ts_tree_root_node(tree.value().get());
    return ts_node_is_error(root) ? std::string{} : std::string(ts_node_type(root));
}

RootedSplit split_rooted_patterns(std::string_view query, std::string_view root_type) {
    RootedSplit out;
    Scanner scanner(query);
    while (!root_type.empty() && scanner.skip_trivia()) {
        const auto pattern = scanner.pattern();
        if (pattern.empty()) {
            return {std::string(query), {}};
        }
        auto& part = starts_at(pattern, root_type) ? out.rooted : out.anywhere;
        part += pattern;
        part += '\n';
    }
    if (out.rooted.empty()) {
        return {std::string(query), {}};
    }
    return out;
}

} // namespace ulsp::analysis::parse
