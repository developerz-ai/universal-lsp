// Values a language writes as statements, and names that have a type only
// when everything written to them agrees (TypeRules::agreeing_writes).
#include "generator.hpp"

#include <algorithm>

namespace ulsp::analysis::types::detail {

TermId Generator::nil() {
    return rules_.nullish.empty() ? store_.unknown() : store_.prim(rules_.nullish.front());
}

TermId Generator::or_null(TermId type) {
    const std::vector<TermId> both{type, nil()};
    return store_.union_of(both);
}

TermId Generator::agreed(std::span<const TermId> values, TSNode at, std::string_view rule) {
    if (values.size() == 1) {
        return values.front();
    }
    const auto out = store_.fresh_var(0);
    solver_.agree(values, out, why(at, rule));
    return out;
}

TermId Generator::value(TSNode n, int depth) {
    const auto* r = rule(n);
    if (r == nullptr) {
        return expr(n, depth);
    }
    switch (r->role) {
    case Role::return_:
        visit(n, depth);
        return store_.prim(kNever); // its value went to the function (return_value)
    case Role::function:
        if (ts_node_is_null(field(n, r->name))) {
            return expr(n, depth);
        }
        visit(n, depth);
        return store_.unknown();
    default:
        return expr(n, depth);
    }
}

TermId Generator::sequence(TSNode n, const NodeRule& r, int depth) {
    const auto parts = named(n);
    const auto alternative = [&](TSNode c) {
        return std::ranges::find(r.alternatives, std::string_view(ts_node_type(c))) !=
               r.alternatives.end();
    };
    const auto statement = [&](TSNode c) {
        return !alternative(c) && std::string_view(ts_node_type(c)) != r.names;
    };
    auto last = parts.size();
    for (std::size_t i = 0; i < parts.size(); ++i) {
        last = statement(parts[i]) ? i : last;
    }
    std::vector<TermId> values;
    if (last == parts.size()) {
        values.push_back(nil());
    }
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i == last || alternative(parts[i])) {
            values.push_back(value(parts[i], depth + 1));
        } else {
            visit(parts[i], depth + 1);
        }
    }
    return agreed(values, n, "sequence");
}

TermId Generator::branch(TSNode n, const NodeRule& r, int depth) {
    std::vector<TermId> values;
    std::vector<TSNode> placed; // parts with neither a field nor a type of their own
    auto tested = field(n, r.present);
    for (const auto& name : r.alternatives) {
        if (name.find_first_of("*?:=") != std::string::npos) {
            placed.push_back(part(n, name));
        }
    }
    // A row with `value` and no alternatives is refused when the plugin loads;
    // a table built otherwise reads it as no `value` at all.
    if (!r.value.empty() && !r.alternatives.empty() &&
        ts_node_is_null(field(n, r.alternatives.front()))) {
        tested = field(n, r.value); // PHP `$a ?: $b`: the condition, when it is something
        placed.push_back(tested);
    }
    const auto excluded = field(n, r.absent);
    for (const auto& [c, held] : all(n)) {
        if (!ts_node_is_named(c)) {
            continue;
        }
        const bool taken = std::ranges::any_of(r.alternatives,
                                               [&](const std::string& name) {
                                                   return (held != nullptr && name == held) ||
                                                          name == ts_node_type(c);
                                               }) ||
                           std::ranges::any_of(placed, [c](TSNode p) { return ts_node_eq(p, c); });
        if (taken) {
            auto v = value(c, depth + 1);
            if (ts_node_eq(c, tested)) {
                v = narrowed(v, Narrow::present, c, "present");
            } else if (ts_node_eq(c, excluded)) {
                v = narrowed(v, Narrow::absent, c, "absent");
            }
            values.push_back(v);
        } else {
            visit(c, depth + 1); // a condition: before or between the branches
        }
    }
    return values.empty() ? nil() : agreed(values, n, "branch");
}

// ---- names every write agrees on --------------------------------------------

TermId Generator::open_slot() {
    const auto type = store_.fresh_var(0);
    track(type);
    return type;
}

void Generator::track(TermId type) {
    if (slot_index_.emplace(type, slots_.size()).second) {
        slots_.push_back({.type = type, .values = {}, .why = {}});
    }
}

void Generator::write(TermId slot, TermId value, TSNode at, std::string_view rule) {
    const auto it = slot_index_.find(slot);
    if (it == slot_index_.end() || value == kNoId) {
        return; // a declared type no write changes, or PHP `static $made;`: no value
    }
    auto& s = slots_[it->second];
    if (s.values.empty()) {
        s.why = why(at, rule);
    }
    s.values.push_back(value);
}

void Generator::close_slots() {
    for (auto& s : slots_) {
        if (incomplete_) {
            s.values.push_back(store_.unknown()); // a write may hide in what was not read
        }
        if (!s.values.empty()) {
            solver_.agree(s.values, s.type, s.why);
        }
    }
}

void Generator::overwrite_unknown(TSNode pattern, int depth) {
    if (too_deep(depth) || cancelled()) {
        incomplete_ = true;
        return;
    }
    const auto* r = rule(pattern);
    if (r != nullptr && r->role == Role::identifier) {
        if (r->constant) {
            return; // `in String => name` matches String, and binds `name`
        }
        if (auto* existing = lookup(text(pattern)); existing != nullptr) {
            write(existing->type, store_.unknown(), pattern, "assignment");
        } else {
            declare_unknown(pattern);
        }
        return;
    }
    if (r != nullptr && r->role == Role::member) {
        bind_target(pattern, store_.unknown(), kNoId, false, false, depth + 1);
        return;
    }
    if (r != nullptr && r->role == Role::call) {
        visit(pattern, depth + 1);
        return;
    }
    if (r != nullptr && !r->value.empty() && ts_node_is_null(field(pattern, r->value))) {
        const auto key = field(pattern, r->name); // `in {store:}` binds `store`
        if (auto* existing = lookup(text(key)); existing != nullptr) {
            write(existing->type, store_.unknown(), key, "assignment");
        } else if (!ts_node_is_null(key)) {
            declare(text(key), {.type = store_.unknown(),
                                .annotated = false,
                                .scheme = std::nullopt,
                                .arity = kNoId});
        }
        return;
    }
    for (const auto c : named(pattern)) {
        overwrite_unknown(c, depth + 1);
    }
}

} // namespace ulsp::analysis::types::detail
