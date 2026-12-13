#include "analysis/parse/locals.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <limits>
#include <tuple>
#include <utility>

namespace ulsp::analysis::parse {

LocalsIndex LocalsIndex::build(const CompiledQuery& locals_query, TSNode root,
                               std::string_view source, const RunOptions& options,
                               RunResult& result) {
    LocalsIndex index;
    // Scope 0 is the whole text: a definition outside every scope is file-local.
    index.scopes_.push_back({0, std::numeric_limits<std::uint32_t>::max(), 0, true});
    std::vector<Definition> definitions;

    const auto scope_id = locals_query.capture_id("local.scope");
    const auto after_id = locals_query.capture_id("local.after");
    RunOptions run = options;
    run.locals = nullptr;
    result = run_query(locals_query, root, source, run, [&](const Match& match) {
        std::uint32_t after = 0;
        for (const auto& c : match.captures) {
            after = c.id == after_id ? ts_node_end_byte(c.node) : after;
        }
        for (const auto& c : match.captures) {
            const auto name = locals_query.capture_name(c.id);
            if (c.id == scope_id) {
                index.scopes_.push_back({ts_node_start_byte(c.node), ts_node_end_byte(c.node), 0,
                                         ts_node_eq(c.node, root)});
            } else if (name == "local.definition" || name.starts_with("local.definition.")) {
                const auto at = ts_node_start_byte(c.node);
                definitions.push_back({node_text(c.node, source), at, 0, std::max(at, after)});
            }
        }
    });

    // AST scope ranges are disjoint or nested. Order ancestors before descendants
    // and retain parent links so lookups can skip entire sibling scopes.
    auto& scopes = index.scopes_;
    std::ranges::sort(scopes, [](const Scope& a, const Scope& b) {
        return std::tuple{a.begin, ~a.end, !a.file_scope} <
               std::tuple{b.begin, ~b.end, !b.file_scope};
    });
    std::uint32_t enclosing = 0;
    for (std::uint32_t i = 1; i < scopes.size(); ++i) {
        while (enclosing != 0 && scopes[enclosing].end <= scopes[i].begin) {
            enclosing = scopes[enclosing].parent;
        }
        scopes[i].parent = enclosing;
        enclosing = i;
    }

    // Sweep definitions and scope starts together to place each definition.
    std::ranges::sort(definitions, {}, &Definition::position);
    index.definitions_.reserve(definitions.size());
    enclosing = 0;
    std::uint32_t next = 1;
    for (auto& d : definitions) {
        while (next < scopes.size() && scopes[next].begin <= d.position) {
            enclosing = next++;
        }
        while (enclosing != 0 && scopes[enclosing].end <= d.position) {
            enclosing = scopes[enclosing].parent;
        }
        d.scope = enclosing;
        index.definitions_.push_back(d);
    }
    std::ranges::sort(index.definitions_, [](const Definition& a, const Definition& b) {
        return std::tie(a.scope, a.name, a.position) < std::tie(b.scope, b.name, b.position);
    });
    return index;
}

std::uint32_t LocalsIndex::scope_at(std::uint32_t position) const {
    const auto next = std::ranges::upper_bound(scopes_, position, {}, &Scope::begin);
    auto scope = static_cast<std::uint32_t>(std::prev(next) - scopes_.begin());
    while (scope != 0 && scopes_[scope].end <= position) {
        scope = scopes_[scope].parent;
    }
    return scope;
}

std::span<const LocalsIndex::Definition>
LocalsIndex::visible(std::uint32_t scope, std::string_view name, std::uint32_t at) const {
    const auto same =
        std::ranges::equal_range(definitions_, std::pair{scope, name}, {},
                                 [](const Definition& d) { return std::pair{d.scope, d.name}; });
    const auto end = std::ranges::find_if(same, [at](const Definition& d) {
        return d.from > at && d.position != at; // its own name is the local already
    });
    return {same.begin(), end};
}

bool LocalsIndex::is_local(TSNode node, std::string_view source) const {
    if (definitions_.empty()) {
        return false;
    }
    const auto name = node_text(node, source);
    const auto at = ts_node_start_byte(node);
    for (auto scope = scope_at(at);; scope = scopes_[scope].parent) {
        if (!visible(scope, name, at).empty()) {
            return true;
        }
        if (scope == 0) {
            return false;
        }
    }
}

std::span<const LocalsIndex::Definition>
LocalsIndex::inner_definitions(TSNode node, std::string_view source) const {
    const auto name = node_text(node, source);
    const auto at = ts_node_start_byte(node);
    for (auto scope = scope_at(at); !scopes_[scope].file_scope; scope = scopes_[scope].parent) {
        if (const auto found = visible(scope, name, at); !found.empty()) {
            return found;
        }
    }
    return {};
}

std::pair<std::uint32_t, std::uint32_t> LocalsIndex::extent(const Definition& definition) const {
    const auto& scope = scopes_[definition.scope];
    return {scope.begin, scope.end};
}

std::optional<LocalsIndex::Site>
LocalsIndex::definition_site(TSNode node, std::string_view source,
                             std::span<const TSNode> excluded_scopes) const {
    if (definitions_.empty()) {
        return std::nullopt;
    }
    const auto name = node_text(node, source);
    // Definition navigation includes bindings introduced later in this scope.
    for (auto i = scope_at(ts_node_start_byte(node));; i = scopes_[i].parent) {
        const auto& scope = scopes_[i];
        if (const auto defs = visible(i, name, std::numeric_limits<std::uint32_t>::max());
            !defs.empty() && std::ranges::none_of(excluded_scopes, [&](TSNode excluded) {
                return !ts_node_is_null(excluded) && scope.begin == ts_node_start_byte(excluded) &&
                       scope.end == ts_node_end_byte(excluded);
            })) {
            return Site{defs.front().position, scope.file_scope};
        }
        if (i == 0) {
            return std::nullopt;
        }
    }
}

} // namespace ulsp::analysis::parse
