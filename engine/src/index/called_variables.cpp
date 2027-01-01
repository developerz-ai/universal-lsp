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

/// Whether `value` is a number or a string and nothing behind it: what `1.let { { 3 } }` gives may
/// be called.
bool is_literal(std::string_view value) {
    const bool quoted = value.starts_with('"') || value.starts_with('\'');
    const auto end = quoted ? value.find(value.front(), 1) + 1 // 0 where that is none
                            : std::min(value.find_first_not_of("0123456789_."), value.size());
    if (end == 0) {
        return false;
    }
    auto rest = value.substr(end);
    rest = rest.substr(std::min(rest.find_first_not_of(" \t\r"), rest.size()));
    if (rest.starts_with("//")) {
        rest = rest.substr(std::min(rest.find('\n'), rest.size()));
    }
    const auto next = after_blanks(rest);
    return next.empty() || std::string_view(";,)}").find(rest.front()) != std::string_view::npos ||
           (rest.front() == '\n' && !next.starts_with('.') && !next.starts_with('?'));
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
        if (value.starts_with('{') || value.starts_with("::") || value.starts_with("fun(") ||
            value.starts_with("fun ")) {
            return true;
        }
        return is_literal(value) ? std::optional(false) : std::nullopt;
    }
    if (!behind.starts_with(':')) {
        return std::nullopt; // `{ fetch -> load() }`, `for (fetch in all)`
    }
    const auto type = after_blanks(behind.substr(1));
    std::size_t end = 0;
    int angles = 0;
    for (int depth = 0; end < type.size(); ++end) {
        const char c = type[end];
        if (angles == 0 && type.substr(end).starts_with("->")) { // `(() -> Int)` is one too
            return true;
        }
        if (depth == 0 && std::string_view(",=){}\n").find(c) != std::string_view::npos) {
            break;
        }
        const bool arrow = c == '>' && end != 0 && type[end - 1] == '-';
        depth += c == '(' || c == '<' ? 1 : 0;
        depth -= c == ')' || (c == '>' && !arrow) ? 1 : 0;
        angles += c == '<' ? 1 : c == '>' && !arrow ? -1 : 0;
    }
    const auto from = std::min(type.find_first_not_of("( \t\r\n"), end);
    const auto to = std::min(type.find_first_of("<?) \t\r\n", from), end);
    const auto called = last_part(type.substr(from, to - from));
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
