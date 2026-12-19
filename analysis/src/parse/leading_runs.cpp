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

/// `pattern` rewritten, when it is `((type)* @capture . NODE ...)`.
std::optional<std::string> lift(std::string_view pattern, LeadingRun& run) {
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
    if (!lead) {
        return std::nullopt;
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

LiftedQuery lift_leading_runs(std::string_view query) {
    LiftedQuery out{.text = std::string(query), .runs = {}};
    Scanner scanner(query);
    while (scanner.skip_trivia()) {
        const auto start = scanner.at();
        const auto pattern = scanner.pattern();
        if (pattern.empty()) {
            break; // unread from here on: left as it is
        }
        LeadingRun run{.pattern_start = start, .node_type = {}, .capture = {}};
        if (auto lifted = lift(pattern, run)) {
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
    open_.clear();
    for (const TSNode child : named_children(parent)) {
        if (std::ranges::find(types_, std::string_view(ts_node_type(child))) != types_.end()) {
            open_.push_back(child);
        } else if (!open_.empty()) {
            const auto begin = static_cast<std::uint32_t>(nodes_.size());
            nodes_.insert(nodes_.end(), open_.begin(), open_.end());
            runs_.emplace(key(child), Range{begin, static_cast<std::uint32_t>(nodes_.size())});
            open_.clear();
        }
    }
}

std::span<const TSNode> LeadingRunIndex::before(TSNode node, std::string_view type) {
    const TSNode parent = parent_of(node);
    if (ts_node_is_null(parent)) {
        return {};
    }
    if (parents_read_.insert(key(parent)).second) {
        read_children(parent);
    }
    const auto found = runs_.find(key(node));
    if (found == runs_.end()) {
        return {};
    }
    const std::span<const TSNode> run(nodes_.data() + found->second.begin,
                                      found->second.end - found->second.begin);
    // Of a run of several types, the part of `type` that ends at the node.
    std::size_t first = run.size();
    while (first > 0 && std::string_view(ts_node_type(run[first - 1])) == type) {
        --first;
    }
    return run.subspan(first);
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
