#include "analysis/parse/locals.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <limits>
#include <tuple>
#include <utility>

namespace ulsp::analysis::parse {

namespace {

using Scope = LocalsIndex::Scope;
using Definition = LocalsIndex::Definition;

struct Region {
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
};

/// Parent links for `scopes`, ancestors ordered before descendants, so lookups
/// can skip entire sibling scopes: AST ranges are disjoint or nested. One range
/// captured twice is one scope.
void nest(std::vector<Scope>& scopes) {
    std::ranges::sort(scopes, [](const Scope& a, const Scope& b) {
        return std::tuple{a.begin, ~a.end, !a.file_scope} <
               std::tuple{b.begin, ~b.end, !b.file_scope};
    });
    std::size_t kept = 0;
    for (std::size_t i = 1; i < scopes.size(); ++i) {
        auto& last = scopes[kept];
        const auto& s = scopes[i];
        if (s.begin == last.begin && s.end == last.end && s.file_scope == last.file_scope) {
            last.function = last.function || s.function;
            last.member = last.member || s.member;
        } else {
            scopes[++kept] = s;
        }
    }
    scopes.resize(kept + 1);
    std::uint32_t enclosing = 0;
    for (std::uint32_t i = 1; i < scopes.size(); ++i) {
        while (enclosing != 0 && scopes[enclosing].end <= scopes[i].begin) {
            enclosing = scopes[enclosing].parent;
        }
        scopes[i].parent = enclosing;
        enclosing = i;
    }
}

/// Moves what `hoisted` regions bind to the function scope around each, where
/// every offset sees it. Not what a scope inside the region binds:
/// `var f = (x) => x` hoists `f` alone. `definitions` by position.
void hoist(std::vector<Definition>& definitions, std::vector<Region>& hoisted,
           const LocalsIndex& index) {
    std::ranges::sort(hoisted, [](const Region& a, const Region& b) {
        return std::tuple{a.begin, ~a.end} < std::tuple{b.begin, ~b.end};
    });
    const auto scopes = index.scopes();
    std::vector<Region> open;
    auto next = hoisted.begin();
    for (auto& d : definitions) {
        for (; next != hoisted.end() && next->begin <= d.position; ++next) {
            while (!open.empty() && open.back().end <= next->begin) {
                open.pop_back();
            }
            open.push_back(*next);
        }
        while (!open.empty() && open.back().end <= d.position) {
            open.pop_back();
        }
        if (open.empty() || d.scope != index.scope_at(open.back().begin)) {
            continue;
        }
        while (d.scope != 0 && !scopes[d.scope].function) {
            d.scope = scopes[d.scope].parent;
        }
        d.from = 0;
    }
}

} // namespace

LocalsIndex LocalsIndex::build(const CompiledQuery& locals_query, TSNode root,
                               std::string_view source, const RunOptions& options,
                               RunResult& result) {
    LocalsIndex index;
    // Scope 0 is the whole text: a definition outside every scope is file-local.
    index.scopes_.push_back(
        {.begin = 0, .end = std::numeric_limits<std::uint32_t>::max(), .file_scope = true});
    std::vector<Definition> definitions;
    std::vector<Region> hoisted;

    const auto after_id = locals_query.capture_id("local.after");
    const auto from_id = locals_query.capture_id("local.scope.from");
    RunOptions run = options;
    run.locals = nullptr;
    result = run_query(locals_query, root, source, run, [&](const Match& match) {
        std::uint32_t after = 0;
        std::uint32_t from = 0; // where a `@local.scope.to` starts its scope
        for (const auto& c : match.captures) {
            after = c.id == after_id ? ts_node_end_byte(c.node) : after;
            from = c.id == from_id ? ts_node_start_byte(c.node) : from;
        }
        for (const auto& c : match.captures) {
            const auto name = locals_query.capture_name(c.id);
            const auto begin = ts_node_start_byte(c.node);
            const auto end = ts_node_end_byte(c.node);
            if (name == "local.scope.to") {
                index.scopes_.push_back({.begin = from, .end = end});
            } else if (name == "local.scope" || name == "local.scope.function" ||
                       name == "local.scope.member") {
                index.scopes_.push_back({.begin = begin,
                                         .end = end,
                                         .file_scope = ts_node_eq(c.node, root),
                                         .function = name == "local.scope.function",
                                         .member = name == "local.scope.member"});
            } else if (name == "local.hoisted") {
                hoisted.push_back({begin, end});
            } else if (name == "local.definition" || name.starts_with("local.definition.")) {
                definitions.push_back({.name = node_text(c.node, source),
                                       .position = begin,
                                       .from = std::max(begin, after),
                                       .deferred = after != 0,
                                       .initializer = name == "local.definition.initializer"});
            }
        }
    });
    nest(index.scopes_);

    // Sweep definitions and scope starts together to place each definition.
    const auto& scopes = index.scopes_;
    std::ranges::sort(definitions, {}, &Definition::position);
    std::uint32_t enclosing = 0;
    std::uint32_t next = 1;
    for (auto& d : definitions) {
        while (next < scopes.size() && scopes[next].begin <= d.position) {
            enclosing = next++;
        }
        while (enclosing != 0 && scopes[enclosing].end <= d.position) {
            enclosing = scopes[enclosing].parent;
        }
        d.scope = enclosing;
    }
    if (!hoisted.empty()) {
        hoist(definitions, hoisted, index);
    }
    std::ranges::sort(definitions, [](const Definition& a, const Definition& b) {
        return std::tie(a.scope, a.name, a.from, a.position) <
               std::tie(b.scope, b.name, b.from, b.position);
    });
    index.definitions_ = std::move(definitions);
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

std::uint32_t LocalsIndex::scope_around(TSNode node) const {
    const auto begin = ts_node_start_byte(node);
    const auto end = ts_node_end_byte(node);
    auto scope = scope_at(begin);
    while (scope != 0 && scopes_[scope].begin >= begin && scopes_[scope].end <= end) {
        scope = scopes_[scope].parent;
    }
    return scope;
}

std::span<const LocalsIndex::Definition> LocalsIndex::named(std::uint32_t scope,
                                                            std::string_view name) const {
    const auto same =
        std::ranges::equal_range(definitions_, std::pair{scope, name}, {},
                                 [](const Definition& d) { return std::pair{d.scope, d.name}; });
    return {same.begin(), same.end()};
}

const LocalsIndex::Definition* LocalsIndex::visible(std::uint32_t scope, std::string_view name,
                                                    std::uint32_t at, bool from_member) const {
    const auto same = named(scope, name);
    const auto ahead = std::ranges::upper_bound(same, at, {}, &Definition::from);
    // Its own name is the local already: the `x` of `local x = x()`.
    for (auto d = ahead; d != same.end() && d->from == ahead->from; ++d) {
        if (d->position == at) {
            return &*d;
        }
    }
    for (auto d = ahead; d != same.begin();) {
        if (--d; !from_member || !d->initializer) {
            return &*d;
        }
    }
    return nullptr;
}

bool LocalsIndex::is_local(TSNode node, std::string_view source) const {
    if (definitions_.empty()) {
        return false;
    }
    const auto name = node_text(node, source);
    const auto at = ts_node_start_byte(node);
    bool from_member = false;
    for (auto scope = scope_at(at);; scope = scopes_[scope].parent) {
        if (visible(scope, name, at, from_member) != nullptr) {
            return true;
        }
        if (scope == 0) {
            return false;
        }
        from_member = from_member || scopes_[scope].member;
    }
}

const LocalsIndex::Definition* LocalsIndex::inner_definition(TSNode node,
                                                             std::string_view source) const {
    const auto name = node_text(node, source);
    const auto at = ts_node_start_byte(node);
    bool from_member = false;
    for (auto scope = scope_at(at); !scopes_[scope].file_scope; scope = scopes_[scope].parent) {
        if (const auto* found = visible(scope, name, at, from_member)) {
            return found;
        }
        from_member = from_member || scopes_[scope].member;
    }
    return nullptr;
}

std::optional<LocalsIndex::Site>
LocalsIndex::definition_site(TSNode node, std::string_view source,
                             std::span<const TSNode> excluded_scopes) const {
    if (definitions_.empty()) {
        return std::nullopt;
    }
    const auto name = node_text(node, source);
    const auto at = ts_node_start_byte(node);
    bool from_member = false;
    for (auto i = scope_at(at);; i = scopes_[i].parent) {
        const auto& scope = scopes_[i];
        const auto defs = named(i, name);
        // Each `local x = ...` is a new variable: the last one seen is meant.
        const auto* last = visible(i, name, at, from_member);
        // Definition navigation includes bindings introduced later in this
        // scope, but not the `x` that `local x = x` is about to declare.
        const auto first = std::ranges::find_if(defs, [&](const Definition& d) {
            return (!d.deferred || d.from <= at || d.position == at) &&
                   !(from_member && d.initializer);
        });
        if (first != defs.end() && std::ranges::none_of(excluded_scopes, [&](TSNode excluded) {
                return !ts_node_is_null(excluded) && scope.begin == ts_node_start_byte(excluded) &&
                       scope.end == ts_node_end_byte(excluded);
            })) {
            return Site{last != nullptr && last->deferred ? last->position : first->position,
                        scope.file_scope};
        }
        if (i == 0) {
            return std::nullopt;
        }
        from_member = from_member || scope.member;
    }
}

} // namespace ulsp::analysis::parse
