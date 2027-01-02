#include "index/called_variables.hpp"

#include "analysis/extract/vocabulary.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "engine/index/symbol_parts.hpp"
#include "index/name_subject.hpp"
#include "index/type_scopes.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>
#include <array>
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

/// `Function0` and its like of Kotlin's library, which a call runs.
bool is_function_type(std::string_view name) {
    constexpr std::array<std::string_view, 6> those{"Function",         "KFunction",
                                                    "KProperty",        "SuspendFunction",
                                                    "KSuspendFunction", "KMutableProperty"};
    return std::ranges::any_of(those, [&](std::string_view each) {
        const auto takes = name.substr(std::min(each.size(), name.size()));
        return name.starts_with(each) && !takes.empty() &&
               (takes == "N" || takes.find_first_not_of("0123456789") == std::string_view::npos);
    });
}

/// What of that library most variables are of, and no call runs.
bool is_plain_type(std::string_view name) {
    constexpr std::array<std::string_view, 39> those{
        "Any",          "Array",      "Boolean",    "BooleanArray",
        "Byte",         "ByteArray",  "Char",       "CharArray",
        "CharSequence", "Collection", "Double",     "DoubleArray",
        "Exception",    "Float",      "FloatArray", "Int",
        "IntArray",     "Iterable",   "Iterator",   "List",
        "Long",         "LongArray",  "Map",        "MutableCollection",
        "MutableList",  "MutableMap", "MutableSet", "Nothing",
        "Number",       "Pair",       "Sequence",   "Set",
        "Short",        "ShortArray", "String",     "StringBuilder",
        "Throwable",    "Triple",     "Unit"};
    return std::ranges::find(those, name) != those.end();
}

/// Whether a value of the type that Kotlin calls `name` runs when it is called; nothing where
/// nobody here can say that.
std::optional<bool> is_called(const IndexSnapshot& snap, std::string_view name) {
    const auto& t = snap.symbols();
    const auto of_the_jvm = [&](auto row) { return speech(t.language(row)) == speech("kotlin"); };
    if (std::ranges::any_of(snap.exact("invoke"), [&](auto row) {
            const auto owner = owner_part(t.qualified_name(row));
            return of_the_jvm(row) && t.name(row) == "invoke" &&
                   (owner == name || related_types(snap, owner, name, "kotlin"));
        })) {
        return std::nullopt;
    }
    TypeScopes scopes(snap);
    bool here = false;
    for (const auto row : snap.exact(name)) {
        if (t.name(row) != name || !of_the_jvm(row) || !analysis::graph::names_type(t.kind[row])) {
            continue;
        }
        const auto& defs = snap.files()[snap.row_file(row)]->extracted->surface().defs;
        const auto def = snap.row_def(row);
        // `interface Load : () -> Int` says nothing of an `invoke`, and no base of it is a name.
        // Nor is known what an alias stands for.
        if (!analysis::extract::names_value(defs.kind[def]) ||
            (defs.modifiers[def] & analysis::extract::modifier::abstract_) != 0 ||
            snap.row_node(row) == kNoIndex ||
            scopes.open_ended(snap.graph().canonical(snap.row_node(row)))) {
            return std::nullopt;
        }
        here = true;
    }
    if (here) {
        return false;
    }
    return is_function_type(name) ? std::optional(true)
                                  : (is_plain_type(name) ? std::optional(false) : std::nullopt);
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
    return is_called(snap, last_part(type.substr(from, to - from)));
}

} // namespace ulsp::indexer
