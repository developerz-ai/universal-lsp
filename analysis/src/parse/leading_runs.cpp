#include "analysis/parse/leading_runs.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "engine/core/error.hpp"
#include "query_scanner.hpp"

#include <algorithm>
#include <optional>

namespace ulsp::analysis::parse {
namespace {

using detail::Scanner;

bool in_node_name(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

/// `(name)` at the start of `text`, spaces allowed inside: its length and the name.
std::optional<std::pair<std::size_t, std::string_view>> plain_node(std::string_view text) {
    if (!text.starts_with('(')) {
        return std::nullopt;
    }
    std::size_t at = 1;
    while (at < text.size() && detail::is_space(text[at])) {
        ++at;
    }
    const auto name_at = at;
    while (at < text.size() && in_node_name(text[at])) {
        ++at;
    }
    const auto name = text.substr(name_at, at - name_at);
    while (at < text.size() && detail::is_space(text[at])) {
        ++at;
    }
    if (name.empty() || at >= text.size() || text[at] != ')') {
        return std::nullopt;
    }
    return std::pair{at + 1, name};
}

/// Whether `@capture` is on a node of `body` too (not counting a predicate's
/// argument): its captures there would share the run's capture id.
bool captured_in(std::string_view body, std::string_view capture) {
    Scanner scanner(body);
    while (scanner.skip_trivia()) {
        const auto rest = scanner.rest();
        if (rest.starts_with('"')) {
            std::size_t end = 1; // past the string, whose text is no capture
            while (end < rest.size() && rest[end] != '"') {
                end += rest[end] == '\\' ? 2U : 1U;
            }
            scanner.skip(std::min(end + 1, rest.size()));
            continue;
        }
        if (rest.starts_with('(')) {
            auto inner = rest.substr(1);
            inner.remove_prefix(std::min(inner.find_first_not_of(" \t\r\n"), inner.size()));
            if (inner.starts_with('#')) {
                (void)scanner.skip_group(); // a predicate: its captures are its arguments
                continue;
            }
        }
        if (rest.starts_with('@')) {
            const auto name_at = scanner.at() + 1;
            (void)scanner.skip_capture();
            if (body.substr(name_at, scanner.at() - name_at) == capture) {
                return true;
            }
            continue;
        }
        scanner.skip(1);
    }
    return false;
}

/// Whether `node` (a group or an alternation) only matches named nodes: the
/// run index places named children alone. `["]" (a)]` may match a `]`.
bool named_only(std::string_view node) {
    if (!node.starts_with('[')) {
        return true; // `(type ...)`, `(_)`: a named node
    }
    Scanner scanner(node.substr(1));
    while (scanner.skip_trivia()) {
        const auto rest = scanner.rest();
        if (rest.starts_with(']')) {
            return true;
        }
        if (rest.starts_with('(')) {
            if (!scanner.skip_group()) {
                return false;
            }
        } else if (rest.starts_with('@')) {
            (void)scanner.skip_capture();
        } else if (rest.find_first_of("*+?") == 0) {
            scanner.skip(1);
        } else {
            return false; // a string, `_`, a field: may be anonymous, or not read here
        }
    }
    return false;
}

/// A lead tree-sitter matches by its type name alone: one the grammar has, and
/// not a supertype (that one matches its subtypes, which the run index does not).
bool liftable_type(const TSLanguage* language, std::string_view type) {
    const TSSymbol symbol = ts_language_symbol_for_name(
        language, type.data(), static_cast<std::uint32_t>(type.size()), true);
    return symbol != 0 && ts_language_symbol_type(language, symbol) != TSSymbolTypeSupertype;
}

/// `pattern` rewritten, when it is `((type)* @capture . NODE ...)`.
std::optional<std::string> lift(std::string_view pattern, const TSLanguage* language,
                                LeadingRun& run) {
    Scanner scanner(pattern);
    if (!pattern.starts_with('(')) {
        return std::nullopt;
    }
    scanner.skip(1);
    if (!scanner.skip_trivia()) {
        return std::nullopt;
    }
    const auto lead_at = scanner.at();
    const auto lead = plain_node(scanner.rest());
    if (!lead || !liftable_type(language, lead->second)) {
        return std::nullopt; // unknown names fail to compile as written; `_` is any node
    }
    scanner.skip(lead->first);
    if (!scanner.skip_trivia() || !scanner.rest().starts_with('*')) {
        return std::nullopt;
    }
    scanner.skip(1);
    if (!scanner.skip_trivia()) {
        return std::nullopt;
    }
    const auto capture_at = scanner.at() + 1;
    if (!scanner.skip_capture() || scanner.at() == capture_at) {
        return std::nullopt;
    }
    const auto capture = pattern.substr(capture_at, scanner.at() - capture_at);
    if (!scanner.skip_trivia() || !scanner.rest().starts_with('.')) {
        return std::nullopt;
    }
    scanner.skip(1);
    if (!scanner.skip_trivia()) {
        return std::nullopt;
    }
    const auto node_at = scanner.at();
    if (!scanner.skip_group()) {
        return std::nullopt;
    }
    const auto node_end = scanner.at();
    if (scanner.skip_trivia() && scanner.rest().find_first_of("*+?") == 0) {
        return std::nullopt; // the node repeats, or may be absent: not this shape
    }
    if (!named_only(pattern.substr(node_at, node_end - node_at))) {
        return std::nullopt; // an anonymous node has no place among the named children
    }
    if (captured_in(pattern.substr(node_at), capture)) {
        return std::nullopt; // the run's capture would take that node's with it
    }

    // The lead gives way to blanks, less the bytes `@capture` needs after the
    // node, so the pattern stays as long as it was.
    const std::string moved = " @" + std::string(capture);
    std::string out(pattern.substr(0, lead_at));
    out.append(node_at - lead_at - moved.size(), ' ');
    out += pattern.substr(node_at, node_end - node_at);
    out += moved;
    out += pattern.substr(node_end);
    run.node_type = lead->second;
    run.capture = capture;
    return out;
}

} // namespace

LiftedQuery lift_leading_runs(std::string_view query, const TSLanguage* language) {
    LiftedQuery out{.text = std::string(query), .runs = {}};
    Scanner scanner(query);
    while (scanner.skip_trivia()) {
        const auto start = scanner.at();
        const auto pattern = scanner.pattern();
        if (pattern.empty()) {
            break; // unread from here on: left as it is
        }
        LeadingRun run{.pattern_start = start, .node_type = {}, .capture = {}};
        if (auto lifted = lift(pattern, language, run)) {
            out.text.replace(start, pattern.size(), *lifted);
            out.runs.push_back(std::move(run));
        }
    }
    if (out.text.size() != query.size()) {
        throw core::InvariantError("parse::lift_leading_runs",
                                   "the query changed length (" + std::to_string(query.size()) +
                                       " -> " + std::to_string(out.text.size()) + " bytes)",
                                   "keep every rewritten pattern as long as the original");
    }
    return out;
}

void LeadingRunIndex::read_children(TSNode parent) {
    const auto begin = static_cast<std::uint32_t>(nodes_.size());
    for (const TSNode child : named_children(parent)) {
        places_.emplace(key(child), Place{begin, static_cast<std::uint32_t>(nodes_.size())});
        nodes_.push_back(child);
    }
}

std::span<const TSNode> LeadingRunIndex::before(TSNode node, std::string_view type) {
    if (ts_node_eq(node, root_)) {
        return {}; // its siblings are outside what the query runs on
    }
    const TSNode parent = parent_of(node);
    if (ts_node_is_null(parent)) {
        return {};
    }
    if (parents_read_.insert(key(parent)).second) {
        read_children(parent);
    }
    const auto found = places_.find(key(node));
    if (found == places_.end()) {
        return {}; // an anonymous node: no named sibling run stands before it
    }
    const auto [begin, at] = found->second;
    auto first = at;
    while (first > begin && std::string_view(ts_node_type(nodes_[first - 1])) == type) {
        --first;
    }
    return {nodes_.data() + first, at - first};
}

void LeadingRunIndex::put(std::uint32_t capture, std::string_view type,
                          std::vector<Capture>& captures) {
    const auto anchor = std::ranges::find(captures, capture, &Capture::id);
    if (anchor == captures.end()) {
        throw core::InvariantError("parse::LeadingRunIndex::put",
                                   "a match of a lifted pattern has no node for its lead",
                                   "lift_leading_runs must put the lead's capture on a node of "
                                   "the pattern that is always there");
    }
    const auto run = before(anchor->node, type);
    std::erase_if(captures, [&](const Capture& c) { return c.id == capture; });
    captures.insert(captures.begin(), run.size(), Capture{});
    for (std::size_t i = 0; i < run.size(); ++i) {
        captures[i] = {capture, run[i]};
    }
}

} // namespace ulsp::analysis::parse
