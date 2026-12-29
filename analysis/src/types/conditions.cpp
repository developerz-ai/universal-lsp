// Names a condition binds: Swift's `if let a = x, let b = y { ... }`, `guard
// let a = x else { ... }`, `while let a = it.next()`. Each name has what
// follows its `=`, never null; `if let a` alone is the `a` around it. A name
// is in force from the condition after it, through the body; never in `else`,
// and after a `guard`, in the scope around. The names of loops, patterns and `catch`
// (declares), and C's preprocessor conditionals with one branch.
#include "analysis/parse/parent_cache.hpp"
#include "generator.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::types::detail {

void Generator::condition_bindings(TSNode n, const NodeRule& r, int depth) {
    auto body = field(n, r.body);
    const bool scoped = !r.body.empty(); // `guard`: no body, its names live on after it
    push_scope({});
    std::vector<std::pair<std::string, Binding>> bound;
    const auto bind = [&](TSNode name, TermId type) {
        (void)bind_target(name, type, kNoId, true, false, depth + 1);
        // What it declared; a name that is no identifier (half-typed code) declares nothing.
        const auto key = std::string(text(name));
        if (const auto it = scopes_.back().names.find(key); it != scopes_.back().names.end()) {
            bound.emplace_back(key, it->second);
        }
    };
    TSNode pending{};
    // `if let a`: the outer `a`, unwrapped; read before this name exists.
    const auto settle = [&] {
        if (ts_node_is_null(pending)) {
            return;
        }
        const auto* outer = lookup(text(pending));
        const auto type = outer == nullptr ? store_.unknown() : outer->type;
        bind(std::exchange(pending, TSNode{}), narrowed(type, Narrow::present, n, "present"));
    };
    bool given = false;       // the token before a name's value (`=`) was read
    bool otherwise = false;   // past `else`: the names are out of force
    std::vector<TSNode> rest; // `else` and what follows it
    for (const auto& c : all(n)) {
        const bool present = c.field != nullptr && c.field == r.present;
        otherwise = otherwise || std::string_view(ts_node_type(c.node)) == "else";
        if (otherwise) { // `if let a = x { } else { ... }`: no body, `else`'s is no body
            if (ts_node_is_named(c.node)) {
                rest.push_back(c.node);
            }
            body = ts_node_eq(c.node, body) ? TSNode{} : body;
            continue;
        }
        if (ts_node_eq(c.node, body)) {
            continue;
        }
        if (!ts_node_is_named(c.node)) {
            given = given || (present && !ts_node_is_null(pending));
            continue;
        }
        if (c.field != nullptr && c.field == r.name) {
            settle();
            pending = c.node;
            given = false;
        } else if (present && given) {
            const auto value = expr(c.node, depth + 1);
            bind(std::exchange(pending, TSNode{}),
                 narrowed(value, Narrow::present, c.node, "present"));
            given = false;
        } else {
            settle();                 // `if let a, a.ok`: no value of its own
            visit(c.node, depth + 1); // other conditions
        }
    }
    settle();
    if (scoped && !ts_node_is_null(body)) {
        visit(body, depth + 1);
    }
    pop_scope();
    for (const auto c : rest) {
        visit(c, depth + 1);
    }
    if (!scoped) {
        for (auto& [name, b] : bound) {
            declare(name, std::move(b));
        }
    }
}

bool Generator::preprocessed(TSNode n, const NodeRule& r, int depth) {
    if (r.alternatives.empty()) {
        return false;
    }
    // An include guard is the way the build goes: `#ifndef STORE_H` (one of
    // `operators`) with no `#else`, whose first child defines the name it
    // tests, under that field. `#ifdef FEATURE` + `#define FEATURE` is none.
    const bool one_branch = std::ranges::none_of(
        r.alternatives, [&](const auto& a) { return !ts_node_is_null(field(n, a)); });
    const bool negated = std::ranges::any_of(all(n), [&](const Child& c) {
        return !ts_node_is_named(c.node) &&
               std::ranges::find(r.operators, ts_node_type(c.node)) != r.operators.end();
    });
    const auto tested = field(n, r.name);
    TSNode first{}; // the child after `tested`
    for (bool next = false; const TSNode c : parse::named_children(n)) {
        if (next) {
            first = c;
            break;
        }
        next = ts_node_eq(c, tested);
    }
    const auto defined = ts_node_is_null(first) ? TSNode{} : raw_field(first, r.name);
    if (one_branch && negated && !ts_node_is_null(defined) && text(defined) == text(tested)) {
        children(n, depth);
        return true;
    }
    // Any other may not be, `#ifdef FEATURE` alone included: what it declares is unknown.
    for (const auto c : named(n)) {
        if (ts_node_type(c) == r.names) {
            declare_unknown(c);
        } else if (!ts_node_eq(c, tested)) {
            visit(c, depth + 1);
        }
    }
    return true;
}

TermId Generator::element_of(TermId subject, TSNode n, std::string_view step) {
    const auto out = store_.fresh_var(solver_.level());
    solver_.add({.kind = ConstraintKind::element,
                 .a = subject,
                 .b = out,
                 .member = store_.intern(step),
                 .first = 0,
                 .count = 0,
                 .why = why(n, "index")});
    return out;
}

TSNode Generator::element_name(TSNode target) {
    const auto is_name = [&](TSNode n) {
        const auto* r = rule(n);
        return r != nullptr && r->role == Role::identifier;
    };
    if (is_name(target)) {
        return target;
    }
    const auto names = named(target);
    if (std::string_view(ts_node_type(target)) == "expression_list") { // Go: `index, value`
        return names.size() == 2 && is_name(names[1]) ? names[1] : TSNode{};
    }
    const auto* r = rule(target); // Swift's `pattern` around one name
    const bool one = r != nullptr && r->role == Role::declares && names.size() == 1;
    return one && is_name(names.front()) ? names.front() : TSNode{};
}

bool Generator::enters(TSNode n, const NodeRule& r, int depth) {
    const auto item = rules_.style == Style::python ? parse::parent_of(n) : TSNode{};
    if (ts_node_is_null(item) || std::string_view(ts_node_type(item)) != "with_item") {
        return false; // `except Broken as e`, `case Till() as t`
    }
    const auto given = named(field(n, r.name));
    const auto* gr = given.size() == 1 ? rule(given.front()) : nullptr;
    const auto parts = named(n);
    if (gr == nullptr || gr->role != Role::identifier || parts.empty()) {
        return false; // `as (a, b)`, `as self.store`
    }
    const auto statement = parse::parent_of(parse::parent_of(item));
    const bool waits = text(ts_node_child(statement, 0)) == "async";
    const auto manager = expr(parts.front(), depth + 1);
    const auto enter = store_.fresh_var(solver_.level());
    solver_.add_read(manager, store_.intern(waits ? "__aenter__" : "__enter__"), enter,
                     why(n, "member"));
    const auto held = store_.fresh_var(solver_.level());
    solver_.called_on(solver_.add_call(enter, {}, held, why(n, "call")), manager);
    overwrite_with(given.front(), waits ? awaited(held, n, "await") : held, false, depth);
    return true;
}

void Generator::declares(TSNode n, const NodeRule& r, int depth) {
    if (preprocessed(n, r, depth) || enters(n, r, depth)) {
        return;
    }
    if (!r.present.empty()) {
        condition_bindings(n, r, depth);
        return;
    }
    const auto target = field(n, r.name);
    const auto note = field(n, r.annotation);
    const auto value = field(n, r.value);
    const auto body = field(n, r.body);
    // `for _, item := range items`: what the names are given one of; not `for (key in object)`.
    const bool each = r.operators.empty() ||
                      std::ranges::find(r.operators, text(field(n, r.field))) != r.operators.end();
    const auto whole = each ? field(n, r.object) : TSNode{};
    // `for (api of all)`, `for (var api of all)`: the `api` there is.
    const auto word = field(n, r.modifier);
    const bool written =
        r.assign || (!r.modifier.empty() && (ts_node_is_null(word) || text(word) == "var"));
    // `if let a = x, let b = y` (Swift): the field may hold more names.
    const auto more = fields(n, r.name);
    const auto listed = [&](TSNode c) {
        return std::string_view(ts_node_type(c)) == r.names ||
               (!ts_node_eq(c, target) &&
                std::ranges::any_of(more, [&](TSNode m) { return ts_node_eq(c, m); }));
    };
    const auto part = [&](TSNode c) {
        return ts_node_eq(c, target) || ts_node_eq(c, note) || ts_node_eq(c, value) ||
               ts_node_eq(c, whole);
    };
    // `value` (a loop's iterable, a pattern's subject) is read before the
    // names exist: `for (Store item : item)` reads the outer `item`.
    TermId matched = kNoId; // what a pattern takes apart: the value, or that of the switch around
    if (!ts_node_is_null(value) && index_.patterns()) {
        matched = expr(value, depth + 1);
    } else if (!ts_node_is_null(value)) {
        visit(value, depth + 1);
    } else if (!matched_.empty() && r.value.empty()) {
        matched = matched_.back();
    }
    const auto element =
        ts_node_is_null(whole) ? kNoId : element_of(read_list(whole, depth + 1), n, kLoopStep);
    // With `body`, the names are in force there only, in a scope of its own;
    // whatever else the node holds is read outside it. An empty body may be no
    // node at all (Kotlin `catch (e: E) { }`): the names still end here.
    const bool scoped = !r.body.empty() && !written;
    if (scoped) {
        for (const auto c : named(n)) {
            if (!part(c) && !listed(c) && !ts_node_eq(c, body)) {
                visit(c, depth + 1);
            }
        }
        push_scope({});
    }
    if (written) {
        // `for x in all`, `rescue => e`: names of the scope around, written to.
        if (ts_node_is_null(target)) {
            overwrite_unknown(n, depth);
            return;
        }
        if (const auto name = element == kNoId ? TSNode{} : element_name(target);
            ts_node_is_null(name)) {
            overwrite_unknown(target, depth);
        } else {
            overwrite_with(name, element, !ts_node_is_null(word), depth);
        }
        for (const auto c : named(n)) {
            if (!part(c)) {
                visit(c, depth + 1);
            }
        }
        return;
    }
    const auto* tr = rule(target);
    TSNode given{};
    if (!ts_node_is_null(note) && tr != nullptr && tr->role == Role::identifier) {
        // `for (Store each : all)`: the name has the type it is declared with.
        // `for (var each : all)`: with what the list holds. A type that is written and not read
        // is not that one: C#'s `foreach (Circle<T> each in shapes)` casts.
        const bool opaque = std::ranges::find(rules_.opaque, text(note)) != rules_.opaque.end();
        const auto type = opaque && element != kNoId ? element : annotation(note, depth + 1);
        (void)bind_target(target, kNoId, type, true, false, depth + 1);
    } else if (index_.patterns() && !ts_node_is_null(target)) {
        const auto taken = element != kNoId ? element : matched;
        bind_pattern(target, taken == kNoId ? store_.unknown() : taken, depth + 1);
    } else if (!ts_node_is_null(target)) {
        declare_unknown(target);
        given = element == kNoId ? TSNode{} : element_name(target);
        if (!ts_node_is_null(given)) {
            declare_typed(given, element);
        } else if (element != kNoId && script()) { // `for (const { id } of rows)`
            bind_pattern(target, element, depth + 1);
        }
    }
    for (const auto c : named(n)) {
        if (listed(c)) {
            declare_unknown(c);
        } else if (scoped ? ts_node_eq(c, body) : !part(c)) {
            visit(c, depth + 1);
        }
    }
    if (scoped) {
        pop_scope();
    } else if (!ts_node_is_null(given) && !ts_node_is_null(field(n, "body"))) {
        declare_unknown(given); // past the loop the name may be an outer one's
    }
}

} // namespace ulsp::analysis::types::detail
