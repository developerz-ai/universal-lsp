#include "analysis/parse/locals.hpp"

#include <algorithm>
#include <cstddef>
#include <limits>
#include <tuple>

namespace ulsp::analysis::parse {

LocalsIndex LocalsIndex::build(const CompiledQuery& locals_query, TSNode root,
                               std::string_view source, const RunOptions& options,
                               RunResult& result) {
    LocalsIndex index;
    // Scope 0 is the whole text: a definition outside every scope is file-local.
    index.scopes_.push_back({0, std::numeric_limits<std::uint32_t>::max(), true});
    std::vector<std::pair<std::string_view, std::uint32_t>> definitions;

    const auto scope_id = locals_query.capture_id("local.scope");
    RunOptions run = options;
    run.locals = nullptr;
    result = run_query(locals_query, root, source, run, [&](const Match& match) {
        for (const auto& c : match.captures) {
            const auto name = locals_query.capture_name(c.id);
            if (c.id == scope_id) {
                index.scopes_.push_back({ts_node_start_byte(c.node), ts_node_end_byte(c.node),
                                         ts_node_eq(c.node, root)});
            } else if (name == "local.definition" || name.starts_with("local.definition.")) {
                definitions.emplace_back(node_text(c.node, source), ts_node_start_byte(c.node));
            }
        }
    });

    // Innermost scope per definition: among scopes containing it, the narrowest.
    std::ranges::sort(index.scopes_, [](const Scope& a, const Scope& b) {
        return std::tie(a.begin, b.end) < std::tie(b.begin, a.end);
    });
    // Sweep in position order with a stack of open scopes; the top is innermost.
    std::ranges::sort(definitions, {}, &std::pair<std::string_view, std::uint32_t>::second);
    index.definitions_.reserve(definitions.size());
    std::vector<std::uint32_t> open;
    std::uint32_t next = 0;
    for (const auto& [name, position] : definitions) {
        while (next < index.scopes_.size() && index.scopes_[next].begin <= position) {
            open.push_back(next++);
        }
        while (!open.empty() && index.scopes_[open.back()].end <= position) {
            open.pop_back();
        }
        index.definitions_.push_back({name, position, open.empty() ? 0 : open.back()});
    }
    std::ranges::sort(index.definitions_, [](const Definition& a, const Definition& b) {
        return std::tie(a.name, a.position) < std::tie(b.name, b.position);
    });
    return index;
}

bool LocalsIndex::is_local(TSNode node, std::string_view source) const {
    const auto name = node_text(node, source);
    const auto at = ts_node_start_byte(node);
    const auto [first, last] = std::ranges::equal_range(definitions_, name, {}, &Definition::name);
    for (auto it = first; it != last && it->position <= at; ++it) {
        const auto& scope = scopes_[it->scope];
        if (scope.begin <= at && at < scope.end) {
            return true;
        }
    }
    return false;
}

std::optional<LocalsIndex::Site>
LocalsIndex::definition_site(TSNode node, std::string_view source,
                             std::span<const TSNode> excluded_scopes) const {
    const auto name = node_text(node, source);
    const auto at = ts_node_start_byte(node);
    const auto [first, last] = std::ranges::equal_range(definitions_, name, {}, &Definition::name);
    const Definition* nearest = nullptr;
    // A Python function's bindings are lexical across its entire body,
    // including reads in closures defined before an assignment.
    for (auto it = first; it != last; ++it) {
        const auto& scope = scopes_[it->scope];
        if (scope.begin <= at && at < scope.end &&
            (nearest == nullptr || nearest->scope < it->scope) &&
            std::ranges::none_of(excluded_scopes, [&](TSNode excluded) {
                return !ts_node_is_null(excluded) && scope.begin == ts_node_start_byte(excluded) &&
                       scope.end == ts_node_end_byte(excluded);
            })) {
            nearest = &*it;
        }
    }
    if (nearest == nullptr) {
        return std::nullopt;
    }
    return Site{nearest->position, scopes_[nearest->scope].file_scope};
}

} // namespace ulsp::analysis::parse
