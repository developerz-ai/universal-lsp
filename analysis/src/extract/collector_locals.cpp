// Uses that a local variable of the same name takes (`@reference.local`):
// after `const run = pick()`, `run()` calls nothing the index knows.
#include "analysis/parse/locals.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "called_on.hpp"
#include "collector.hpp"
#include "collector_nodes.hpp"
#include "interner.hpp"

#include <tree_sitter/api.h>

#include <algorithm>
#include <compare>
#include <iterator>
#include <set>
#include <span>
#include <tuple>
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

bool is_function(std::string_view type) {
    return type == "arrow_function" || type == "function_expression" || type == "function";
}

using Range = std::pair<std::uint32_t, std::uint32_t>;

bool is_loop(std::string_view type) {
    return type == "for_statement" || type == "for_in_statement" || type == "while_statement" ||
           type == "do_statement";
}

/// The innermost statement around `node` inside `function` (a declaration
/// counts), or the function itself when there is none (`async () => f(await x)`).
Range statement_of(TSNode node, TSNode function) {
    for (auto up = parse::parent_of(node); !ts_node_is_null(up) && !ts_node_eq(up, function);
         up = parse::parent_of(up)) {
        const std::string_view type = ts_node_type(up);
        if (type != "statement_block" && (has(type, "statement") || has(type, "declaration"))) {
            return {ts_node_start_byte(up), ts_node_end_byte(up)};
        }
    }
    return {ts_node_start_byte(function), ts_node_end_byte(function)};
}

/// Where an async function suspends, its own `await`s (not those of a
/// function inside it), read once. Source order is not evaluation order: an
/// operand runs before its `await`, a destructuring default after the value
/// it destructures. So code a statement shares with an `await` counts as
/// after it unless it is that `await`'s operand; so does code in a loop that
/// awaits, every pass after the first.
struct Suspensions {
    struct Await {
        Range statement;
        Range expression; // `await x` whole: its operand runs before it suspends
    };

    std::vector<Await> awaits;   // by statement start
    std::uint32_t first_end = 0; // where the earliest `await` to finish ends
    std::vector<Range> loops;    // that await: merged, sorted

    explicit Suspensions(TSNode function) {
        std::vector<Range> all_loops;
        parse::TreeCursor cursor(function);
        for (;;) {
            const TSNode at = cursor.node();
            const std::string_view type = ts_node_type(at);
            if (type == "await") { // the keyword: of `await x`, or of `for await`
                const TSNode up = parse::parent_of(at);
                const TSNode whole =
                    std::string_view(ts_node_type(up)) == "await_expression" ? up : at;
                awaits.push_back({statement_of(whole, function),
                                  {ts_node_start_byte(whole), ts_node_end_byte(whole)}});
            } else if (is_loop(type)) {
                all_loops.emplace_back(ts_node_start_byte(at), ts_node_end_byte(at));
            }
            const bool inner =
                !ts_node_eq(at, function) && (has(type, "function") || has(type, "method"));
            if (!inner && ts_tree_cursor_goto_first_child(cursor.get())) {
                continue;
            }
            while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
                if (!ts_tree_cursor_goto_parent(cursor.get())) {
                    break;
                }
            }
            if (ts_node_eq(cursor.node(), function)) {
                break;
            }
        }
        if (awaits.empty()) {
            return;
        }
        std::ranges::sort(awaits, {}, [](const Await& a) { return a.statement; });
        std::vector<std::uint32_t> starts;
        starts.reserve(awaits.size());
        first_end = awaits.front().expression.second;
        for (const auto& a : awaits) {
            starts.push_back(a.expression.first);
            first_end = std::min(first_end, a.expression.second);
        }
        std::ranges::sort(starts);
        std::ranges::sort(all_loops);
        for (const auto& loop : all_loops) {
            const auto await = std::ranges::lower_bound(starts, loop.first);
            const bool awaits_in = await != starts.end() && *await < loop.second;
            if (awaits_in && (loops.empty() || loop.first >= loops.back().second)) {
                loops.push_back(loop); // one inside a kept one adds nothing
            }
        }
    }

    /// Whether code at `position` can run after the function suspended.
    [[nodiscard]] bool reach(std::uint32_t position) const {
        if (awaits.empty()) {
            return false;
        }
        if (first_end <= position) {
            return true;
        }
        const auto after = std::ranges::upper_bound(loops, position, {}, &Range::first);
        if (after != loops.begin() && position < std::prev(after)->second) {
            return true;
        }
        // No `await` ends before `position`: one whose statement starts before it
        // either holds it (at most its depth of them) or shares a statement with it.
        for (const auto& a : awaits) {
            if (a.statement.first > position) {
                break;
            }
            const bool operand = a.expression.first <= position && position < a.expression.second;
            if (position < a.statement.second && !operand) {
                return true;
            }
        }
        return false;
    }
};

/// Which function scopes run where they are written, `(() => run())()`, each
/// read once however many uses are inside it.
class RunsAtOnce {
public:
    RunsAtOnce(const parse::LocalsIndex& locals, std::pmr::memory_resource* memory)
        : locals_(locals), by_scope_(memory), suspensions_(memory) {}

    /// Whether a function around `use` sees `local` from outside: it runs
    /// later than where it is written, unless it runs at once right there and,
    /// if async, has not suspended before `use`.
    bool runs_later(TSNode use, const parse::LocalsIndex::Definition& local) {
        const auto scopes = locals_.scopes();
        const auto at = ts_node_start_byte(use);
        TSNode node = use; // climbs to each function scope not read yet
        for (auto s = locals_.scope_at(at); s != local.scope; s = scopes[s].parent) {
            // A body that ends with the local's scope is that of the function the
            // local is a parameter of.
            if (!scopes[s].function ||
                (scopes[s].parent == local.scope && scopes[s].end == scopes[local.scope].end)) {
                continue;
            }
            auto found = by_scope_.find(s);
            if (found == by_scope_.end()) {
                found = by_scope_.emplace(s, read(scopes[s], node)).first;
            }
            const Status& status = found->second;
            if (status.later) {
                return true;
            }
            if (!ts_node_is_null(status.async) && suspensions(status.async).reach(at)) {
                return true;
            }
        }
        return false;
    }

private:
    struct Status {
        bool later = true;
        TSNode async{}; // the async function it is, or the body of, when it runs at once
    };

    /// The status of `scope`, its node found by climbing `node` to it.
    static Status read(const parse::LocalsIndex::Scope& scope, TSNode& node) {
        while (!ts_node_is_null(node) &&
               (ts_node_start_byte(node) != scope.begin || ts_node_end_byte(node) != scope.end)) {
            node = parse::parent_of(node);
        }
        if (ts_node_is_null(node)) {
            return {}; // no node spans it: runs later, as an unknown function may
        }
        // A block body is a scope of its own; `() => () => f()` has a function there.
        TSNode function = node;
        if (std::string_view(ts_node_type(node)) == "statement_block") {
            function = parse::parent_of(node);
        }
        if (ts_node_is_null(function) || !is_function(ts_node_type(function)) ||
            !called_where_written(function)) {
            return {}; // a declaration, a method, a generator, a callback
        }
        const bool async = std::string_view(ts_node_type(ts_node_child(function, 0))) == "async";
        return {.later = false, .async = async ? function : TSNode{}};
    }

    /// `(() => run())()`: the function is what the call calls.
    static bool called_where_written(TSNode function) {
        auto callee = function;
        auto up = parse::parent_of(function);
        while (!ts_node_is_null(up) &&
               std::string_view(ts_node_type(up)) == "parenthesized_expression") {
            callee = up;
            up = parse::parent_of(up);
        }
        return !ts_node_is_null(up) && std::string_view(ts_node_type(up)) == "call_expression" &&
               ts_node_eq(parse::field(up, "function"), callee);
    }

    const Suspensions& suspensions(TSNode function) {
        const auto start = ts_node_start_byte(function);
        auto found = suspensions_.find(start);
        if (found == suspensions_.end()) {
            found = suspensions_.emplace(start, Suspensions(function)).first;
        }
        return found->second;
    }

    const parse::LocalsIndex& locals_;
    std::pmr::unordered_map<std::uint32_t, Status> by_scope_;
    std::pmr::unordered_map<std::uint32_t, Suspensions>
        suspensions_; // by an async function's start
};

} // namespace

/// Not hidden is a use whose local is an import, a recorded parameter or a
/// definition, or gets one assigned before it (`let run; run = () => {}`), or
/// anywhere when the use is in a function that runs later: those resolve.
/// Nor one with a definition of the name nearer than the local. What a read
/// means by a parameter is no reference: that one is hidden. A name is not read
/// where it is declared: `[a]` of `const [a] = all`, `b` of `export { a as b }`.
/// Of a function that its scope assigns anew under a condition (Python's `def pick(row): ...`,
/// then `if fast: pick = first`) a use may mean either: it is guarded.
void Collector::find_locals(const parse::LocalsIndex& locals) {
    std::pmr::unordered_set<std::uint32_t> known(scratch_);      // locals that resolve, by position
    std::pmr::unordered_set<std::uint32_t> parameters(scratch_); // for all but a read
    std::pmr::vector<Declared> declared(scratch_);
    // A local's position -> that of the first definition assigned to it.
    std::pmr::unordered_map<std::uint32_t, std::uint32_t> assigned(scratch_);
    std::pmr::set<std::pair<std::uint32_t, std::string_view>> functions(scratch_); // by scope
    RunsAtOnce at_once(locals, scratch_);
    const auto from = std::exchange(located_, {.defs = defs_.size(),
                                               .params = params_.size(),
                                               .imports = imports_.size(),
                                               .refs = refs_.size()});
    routes_.bind([&](TSNode name) -> std::optional<std::uint32_t> {
        const auto site = locals.definition_site(name, source_);
        return site ? std::optional(site->position) : std::nullopt;
    });
    find_bound_types(locals, from.refs);
    find_called_on(std::span(params_).subspan(from.params), locals, source_);
    if (maybe_local_.empty()) {
        return;
    }
    for (const auto& p : std::span(params_).subspan(from.params)) {
        parameters.insert(ts_node_start_byte(p.name));
    }
    for (const auto& i : std::span(imports_).subspan(from.imports)) {
        if (!ts_node_is_null(i.name)) {
            known.insert(ts_node_start_byte(i.name));
        }
    }
    for (const auto& d : std::span(defs_).subspan(from.defs)) {
        if (no_defs_.contains(d.node.id)) {
            continue;
        }
        const auto at = ts_node_start_byte(d.name);
        const auto* local = locals.inner_definition(d.name, source_);
        known.insert(at); // a member too, where a bare name means one: a class body's
        // `exports.run = ...`, `{ run: ... }`, a method: no bare name means them.
        if (d.kind == DefKind::method || d.kind == DefKind::field ||
            !ts_node_is_null(d.qualifier) || has(ts_node_type(d.name), "property")) {
            continue;
        }
        const std::string_view type = ts_node_type(d.node);
        if (local != nullptr && local->position != at && has(type, "assignment")) {
            const auto [first, inserted] = assigned.try_emplace(local->position, at);
            first->second = std::min(first->second, at);
        }
        if (type == "function_definition" && local != nullptr && local->position == at) {
            functions.emplace(local->scope, local->name);
        }
        if (has(type, "declar")) {
            declared.push_back(
                {locals.scope_around(d.node), parse::node_text(d.name, source_), at});
        }
    }
    std::ranges::sort(declared);
    std::pmr::unordered_set<std::uint32_t> declares(scratch_);
    for (const auto& d : locals.definitions()) {
        declares.insert(d.position);
    }
    for (const auto& [use, read] : maybe_local_) {
        if (read && declares.contains(ts_node_start_byte(use))) {
            hidden_reads_.insert(span_key(use));
            continue;
        }
        const auto* local = locals.inner_definition(use, source_);
        if (local == nullptr || known.contains(local->position) ||
            (!read && parameters.contains(local->position))) {
            continue;
        }
        if (functions.contains({local->scope, local->name})) {
            reassigned_.insert(span_key(use));
            continue;
        }
        const auto at = ts_node_start_byte(use);
        if (const auto first = assigned.find(local->position);
            first != assigned.end() && (first->second < at || at_once.runs_later(use, *local))) {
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
            (read ? hidden_reads_ : hidden_).insert(span_key(use));
            if (read && parameters.contains(local->position)) {
                parameter_reads_.insert(span_key(use));
            }
        }
    }
    maybe_local_.clear();
}

/// The type of each `@qualifier` that is a local a `@binding` declares, from its reference
/// `first` on. None where an import between the two may give the type's name another meaning.
void Collector::find_bound_types(const parse::LocalsIndex& locals, std::size_t first) {
    if (bound_types_.empty()) {
        return;
    }
    std::vector<std::pair<std::string_view, std::uint32_t>> imported; // name, where
    for (const auto& i : imports_) {
        if (!ts_node_is_null(i.name)) {
            imported.emplace_back(parse::node_text(i.name, source_, i.name_cut),
                                  ts_node_start_byte(i.name));
        }
    }
    std::ranges::sort(imported);
    for (auto& r : std::span(refs_).subspan(first)) {
        if (ts_node_is_null(r.owner) || ts_node_child_count(r.owner) != 0) {
            continue;
        }
        const auto at = ts_node_start_byte(r.owner);
        const auto* local = locals.definition(parse::node_text(r.owner, source_), at);
        const auto bound =
            local == nullptr ? bound_types_.end() : bound_types_.find(local->position);
        if (bound == bound_types_.end()) {
            continue;
        }
        const auto type = parse::node_text(bound->second, source_);
        const std::pair after{type.substr(0, type.find('.')), ts_node_start_byte(bound->second)};
        const auto next = std::ranges::upper_bound(imported, after);
        const bool renamed =
            next != imported.end() && next->first == after.first && next->second < at;
        r.type = renamed ? r.type : bound->second;
    }
    bound_types_.clear(); // of this tree
}

void Collector::own_attributes(FileFacts& f, Interner& intern, Rows& rows) {
    if (f.language != "python") {
        return;
    }
    const auto& defs = f.defs;
    const auto class_of = [&](std::uint32_t row) {
        auto d = f.refs.enclosing[row];
        while (d != kNone && !names_type(defs.kind[d])) {
            d = defs.parent[d];
        }
        return d;
    };
    const auto key = [](std::uint32_t cls, StrRef name) {
        return std::tuple{cls, name.offset, name.length};
    };
    std::set<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>> declared;
    std::set<std::tuple<std::uint32_t, std::uint32_t, std::uint32_t>> assigned;
    std::set<std::uint32_t> derived;
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        declared.insert(key(defs.parent[d], defs.name[d]));
    }
    const auto on_self = [&](std::uint32_t row) { return f.str(f.refs.receiver[row]) == "self"; };
    for (std::uint32_t r = 0; r < f.refs.size(); ++r) {
        if (f.refs.context[r] == RefContext::inherit) {
            derived.insert(f.refs.enclosing[r]);
        } else if (f.refs.context[r] == RefContext::write && on_self(r)) {
            assigned.insert(key(class_of(r), f.refs.name[r]));
        }
    }
    for (std::uint32_t r = 0; r < f.refs.size(); ++r) {
        const auto context = f.refs.context[r];
        if ((context != RefContext::read && context != RefContext::write) || !on_self(r)) {
            continue;
        }
        const auto cls = class_of(r);
        const auto name = key(cls, f.refs.name[r]);
        if (cls == kNone || !assigned.contains(name) || declared.contains(name)) {
            continue;
        }
        if (derived.contains(cls)) {
            f.refs.receiver[r] = intern(kOwnAttribute);
        } else {
            rows.local_writes.push_back(r);
        }
    }
    std::ranges::sort(rows.local_writes);
    const auto twice = std::ranges::unique(rows.local_writes);
    rows.local_writes.erase(twice.begin(), twice.end());
}

} // namespace ulsp::analysis::extract::detail
