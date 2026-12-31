#include "index/called_variables.hpp"

#include "analysis/graph/vocabulary.hpp"
#include "engine/index/symbol_parts.hpp"
#include "index/name_subject.hpp"

#include <algorithm>
#include <cstddef>

namespace ulsp::indexer {
namespace {

std::string_view after_blanks(std::string_view text) {
    return text.substr(std::min(text.find_first_not_of(" \t\r\n"), text.size()));
}

} // namespace

bool begins_arguments(std::string_view behind, std::string_view language) {
    behind = after_blanks(behind);
    return behind.starts_with('(') || (language == "kotlin" && behind.starts_with('{'));
}

std::optional<bool> holds_a_function(const IndexSnapshot& snap, std::string_view behind) {
    behind = after_blanks(behind);
    if (behind.starts_with('=')) {
        const auto value = after_blanks(behind.substr(1));
        if (value.starts_with('{') || value.starts_with("::") || value.starts_with("fun")) {
            return true;
        }
        const bool literal = value.find_first_of("\"'0123456789") == 0;
        return literal ? std::optional(false) : std::nullopt;
    }
    if (!behind.starts_with(':')) {
        return std::nullopt; // `{ fetch -> load() }`, `for (fetch in all)`
    }
    const auto type = after_blanks(behind.substr(1));
    std::size_t end = 0;
    for (int depth = 0; end < type.size(); ++end) {
        const char c = type[end];
        if (depth == 0 && type.substr(end).starts_with("->")) {
            return true;
        }
        if (depth == 0 && std::string_view(",=){}\n").find(c) != std::string_view::npos) {
            break;
        }
        const bool arrow = c == '>' && end != 0 && type[end - 1] == '-';
        depth += c == '(' || c == '<' ? 1 : 0;
        depth -= c == ')' || (c == '>' && !arrow) ? 1 : 0;
    }
    const auto called = last_part(type.substr(0, std::min(end, type.find_first_of("<? \t\r\n"))));
    const auto& t = snap.symbols();
    const bool other_name = std::ranges::any_of(snap.exact(called), [&](auto row) {
        return t.name(row) == called && t.kind[row] == analysis::graph::NodeKind::type;
    });
    const bool runs = std::ranges::any_of(snap.exact("invoke"), [&](auto row) {
        return owner_part(t.qualified_name(row)) == called;
    });
    return other_name || runs ? std::nullopt : std::optional(false);
}

} // namespace ulsp::indexer
