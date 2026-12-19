// Uses that a local variable of the same name takes (`@reference.local`):
// after `const run = pick()`, `run()` calls nothing the index knows.
#include "analysis/parse/locals.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "collector.hpp"
#include "collector_nodes.hpp"

#include <tree_sitter/api.h>

#include <algorithm>
#include <compare>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

bool has(std::string_view type, std::string_view word) {
    return type.find(word) != std::string_view::npos;
}

/// A definition that declares its name in `scope`, beside the locals there.
struct Declared {
    std::uint32_t scope;
    std::string_view name;
    std::uint32_t at;

    friend auto operator<=>(const Declared&, const Declared&) = default;
};

/// Whether function `node` holds an `await` of its own, which suspends it
/// there: what follows runs later. One in a function inside it does not.
bool awaits(TSNode node) {
    parse::TreeCursor cursor(node);
    for (;;) {
        const TSNode at = cursor.node();
        const std::string_view type = ts_node_type(at);
        if (type == "await") {
            return true;
        }
        const bool inner = !ts_node_eq(at, node) && (has(type, "function") || has(type, "method"));
        if (!inner && ts_tree_cursor_goto_first_child(cursor.get())) {
            continue;
        }
        while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                return false;
            }
        }
    }
}

/// Whether function `node` runs, all of it, where it is written:
/// `(() => run())()`. An async one that awaits runs on later; a generator's
/// body does not run when it is called, so its type is none of these.
bool called_at_once(TSNode node) {
    auto callee = node;
    auto up = parse::parent_of(node);
    while (!ts_node_is_null(up) &&
           std::string_view(ts_node_type(up)) == "parenthesized_expression") {
        callee = up;
        up = parse::parent_of(up);
    }
    if (ts_node_is_null(up) || std::string_view(ts_node_type(up)) != "call_expression" ||
        !ts_node_eq(ts_node_child_by_field_name(up, "function", 8), callee)) {
        return false;
    }
    const bool async = std::string_view(ts_node_type(ts_node_child(node, 0))) == "async";
    return !async || !awaits(node);
}

/// The functions around `use` that run at once: the start of each, and of
/// its block, sorted. They run before what follows them. `cache` keeps the
/// answer for each function by its start, for every use inside it.
std::vector<std::uint32_t> run_at_once(TSNode use,
                                       std::pmr::unordered_map<std::uint32_t, bool>& cache) {
    std::vector<std::uint32_t> out;
    for (auto node = parse::parent_of(use); !ts_node_is_null(node); node = parse::parent_of(node)) {
        const std::string_view type = ts_node_type(node);
        if (type != "arrow_function" && type != "function_expression" && type != "function") {
            continue;
        }
        const auto start = ts_node_start_byte(node);
        auto [found, inserted] = cache.try_emplace(start, false);
        if (inserted) {
            found->second = called_at_once(node);
        }
        if (!found->second) {
            continue;
        }
        out.push_back(start);
        // A block body is a scope of its own; `() => () => f()` has a function there.
        if (const auto body = ts_node_child_by_field_name(node, "body", 4);
            !ts_node_is_null(body) && std::string_view(ts_node_type(body)) == "statement_block") {
            out.push_back(ts_node_start_byte(body));
        }
    }
    std::ranges::sort(out);
    return out;
}

/// Whether a function around `use` sees `local` from outside: it runs later
/// than where it is written, unless it runs at once right there.
bool runs_later(const parse::LocalsIndex& locals, TSNode use,
                const parse::LocalsIndex::Definition& local,
                std::pmr::unordered_map<std::uint32_t, bool>& cache) {
    const auto scopes = locals.scopes();
    std::optional<std::vector<std::uint32_t>> at_once; // read when a function is met
    for (auto s = locals.scope_at(ts_node_start_byte(use)); s != local.scope;
         s = scopes[s].parent) {
        // A body that ends with the local's scope is that of the function the
        // local is a parameter of.
        if (!scopes[s].function ||
            (scopes[s].parent == local.scope && scopes[s].end == scopes[local.scope].end)) {
            continue;
        }
        if (!at_once) {
            at_once = run_at_once(use, cache);
        }
        if (!std::ranges::binary_search(*at_once, scopes[s].begin)) {
            return true;
        }
    }
    return false;
}

} // namespace

/// Not hidden is a use whose local is an import, a recorded parameter or a
/// definition, or gets one assigned before it (`let run; run = () => {}`), or
/// anywhere when the use is in a function that runs later: those resolve.
/// Nor one with a definition of the name nearer than the local.
void Collector::find_locals(const parse::LocalsIndex& locals) {
    std::pmr::unordered_set<std::uint32_t> known(scratch_); // locals that resolve, by position
    std::pmr::vector<Declared> declared(scratch_);
    // A local's position -> that of the first definition assigned to it.
    std::pmr::unordered_map<std::uint32_t, std::uint32_t> assigned(scratch_);
    std::pmr::unordered_map<std::uint32_t, bool> at_once(scratch_); // by a function's start
    const auto from = std::exchange(
        located_, {.defs = defs_.size(), .params = params_.size(), .imports = imports_.size()});
    if (maybe_local_.empty()) {
        return;
    }
    for (const auto& p : std::span(params_).subspan(from.params)) {
        known.insert(ts_node_start_byte(p.name));
    }
    for (const auto& i : std::span(imports_).subspan(from.imports)) {
        if (!ts_node_is_null(i.name)) {
            known.insert(ts_node_start_byte(i.name));
        }
    }
    for (const auto& d : std::span(defs_).subspan(from.defs)) {
        // `exports.run = ...`, `{ run: ... }`, a method: no bare name means them.
        if (d.kind == DefKind::method || d.kind == DefKind::field ||
            !ts_node_is_null(d.qualifier) || has(ts_node_type(d.name), "property")) {
            continue;
        }
        const auto at = ts_node_start_byte(d.name);
        const std::string_view type = ts_node_type(d.node);
        if (const auto* local = locals.inner_definition(d.name, source_); local != nullptr) {
            if (local->position == at) {
                known.insert(at);
            } else if (has(type, "assignment")) {
                const auto [first, inserted] = assigned.try_emplace(local->position, at);
                first->second = std::min(first->second, at);
            }
        }
        if (has(type, "declar")) {
            declared.push_back(
                {locals.scope_around(d.node), parse::node_text(d.name, source_), at});
        }
    }
    std::ranges::sort(declared);
    for (const auto& use : maybe_local_) {
        const auto* local = locals.inner_definition(use, source_);
        if (local == nullptr || known.contains(local->position)) {
            continue;
        }
        const auto at = ts_node_start_byte(use);
        if (const auto first = assigned.find(local->position);
            first != assigned.end() &&
            (first->second < at || runs_later(locals, use, *local, at_once))) {
            continue;
        }
        // Between the local and the use, from the innermost scope out.
        const auto nearer = [&](std::uint32_t scope) {
            const auto after = scope == local->scope ? local->position : 0;
            const auto d = std::ranges::lower_bound(declared, Declared{scope, local->name, after});
            return d != declared.end() && d->scope == scope && d->name == local->name && d->at < at;
        };
        auto scope = locals.scope_at(at);
        while (scope != local->scope && !nearer(scope)) {
            scope = locals.scopes()[scope].parent;
        }
        if (scope == local->scope && !nearer(scope)) {
            hidden_.insert(span_key(use));
        }
    }
    maybe_local_.clear();
}

} // namespace ulsp::analysis::extract::detail
