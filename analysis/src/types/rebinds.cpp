// Names given a value that nothing types: by a pattern, a loop, an import, a `case`. What
// held such a name before may hold the other value too by the time it is read, wherever the
// text puts that read: in a loop, in a function that runs later.
#include "analysis/parse/parent_cache.hpp"
#include "generator.hpp"

#include <algorithm>

namespace ulsp::analysis::types::detail {
namespace {

/// The name alone in `n`, `api` of `case api:`; null for `case Color.RED:`, which is read.
TSNode sole_name(TSNode n) {
    return std::string_view(ts_node_type(n)) == "dotted_name" && ts_node_named_child_count(n) == 1
               ? ts_node_named_child(n, 0)
               : TSNode{};
}

/// The table of Lua's global names.
constexpr std::string_view kGlobals = "_G";

/// `export const all = [...]`, of the name `target`.
bool exported(TSNode target) {
    auto around = target;
    for (int up = 0; up < 3 && !ts_node_is_null(around); ++up) {
        around = parse::parent_of(around);
    }
    return !ts_node_is_null(around) && std::string_view(ts_node_type(around)) == "export_statement";
}

} // namespace

TermId Generator::untyped() {
    const auto value = store_.fresh_var(solver_.level());
    solver_.open_parameter(value);
    return value;
}

void Generator::hand_on(TermId value) {
    if (holds_anything()) {
        solver_.doubts().handed.push_back(value);
    }
}

void Generator::hand_on(Binding& name) {
    if (!name.handed) {
        name.handed = true;
        hand_on(name.type);
    }
}

TermId Generator::held_value(TSNode n, int depth) {
    const auto* r = script() || rules_.style == Style::python ? rule(n) : nullptr;
    const bool elsewhere =
        r != nullptr && r->role == Role::identifier && lookup(text(n)) == nullptr;
    return elsewhere ? receiver(n, depth) : expr(n, depth);
}

TermId Generator::read_list(TSNode n, int depth) {
    const auto* r = rule(n);
    if (r != nullptr && r->role == Role::identifier && script() && lookup(text(n)) == nullptr) {
        return receiver(n, depth); // `rows[0]` of an import
    }
    if (r != nullptr && r->role == Role::identifier && holds_anything()) {
        return identifier(n, *r, false);
    }
    const auto list = expr(n, depth);
    if (r == nullptr || r->role != Role::array) {
        hand_on(list); // `self.all[0]`: of a list that others have
    }
    return list;
}

void Generator::new_variable(TSNode target, TermId x, bool declares, bool global) {
    if (!holds_anything()) {
        return;
    }
    const auto name = text(target);
    const bool python = rules_.style == Style::python;
    const bool file = scopes_.size() == 1;
    // `api = Api()` of a Python module is written as its member (`a.api = other`), a Lua
    // global by its name, from any file.
    if (python ? file : global && !declares) {
        solver_.doubts().open_member(x, python ? kNoId : store_.intern(kGlobals),
                                     store_.intern(name));
        hand_on(x);
    } else if ((file && exported(target)) || unbound_.contains(name)) {
        hand_on(x); // to another file, to a function written above it
    }
    if (python) {
        variables_.push_back(x);
    }
    auto& here = scopes_.back();
    if (here.elsewhere.contains(name)) {
        equal(x, untyped(), target, "assignment");
    }
    if (!declares && !global && (!python || here.outer.contains(name))) {
        for (auto& scope : scopes_) {
            scope.elsewhere.insert(name); // the variable is one that is declared below
        }
    }
}

bool Generator::writes_var(TSNode target) {
    const auto name = text(target);
    auto at = scopes_.size() - 1;
    while (at > 0 && !scopes_[at].function && !scopes_[at].space &&
           !scopes_[at].names.contains(name)) {
        --at;
    }
    if (const auto known = scopes_[at].names.find(name); known != scopes_[at].names.end()) {
        return !known->second.constant; // `interface Till {}`, beside `var Till: TillMaker`
    }
    const auto body = scopes_[at].function ? at + 1 : at;
    if (scopes_.size() - 1 <= body) {
        return false;
    }
    const auto x = store_.fresh_var(solver_.level()); // in a block, and read past it too
    scopes_[at].names.emplace(
        std::string(name),
        Binding{.type = x, .annotated = false, .scheme = std::nullopt, .arity = kNoId});
    new_variable(target, x, true, false);
    return true;
}

void Generator::declare_unknown(TSNode pattern) {
    // Iterative: a name too deep to declare would be read as an outer one's.
    std::vector<TSNode> pending;
    if (!ts_node_is_null(pattern)) {
        pending.push_back(pattern);
    }
    while (!pending.empty() && !cancelled()) {
        const auto n = pending.back();
        pending.pop_back();
        const std::string_view type = ts_node_type(n);
        const auto* r = rule(n);
        const bool name = r != nullptr && r->role == Role::identifier;
        if (name || (type.find("identifier") != std::string_view::npos &&
                     ts_node_named_child_count(n) == 0)) {
            declare(text(n), {.type = store_.unknown(),
                              .annotated = true,
                              .scheme = std::nullopt,
                              .arity = kNoId});
            continue;
        }
        const auto inner = named(n);
        pending.insert(pending.end(), inner.rbegin(), inner.rend());
    }
}

void Generator::given(std::string_view name, TermId value, bool by_import) {
    if (rules_.style != Style::python) {
        return;
    }
    auto& scope = scopes_.back().outer.contains(name) ? scopes_.front() : scopes_.back();
    auto& values = scope.given[name];
    if (by_import) {
        scope.imported.insert(name);
    } else {
        values.push_back(value);
    }
    if (scope.imported.contains(name) && !values.empty()) {
        auto& beside = solver_.doubts().beside_import[store_.intern(name)];
        beside.insert(beside.end(), values.begin(), values.end());
        values.clear();
    }
}

void Generator::overwrite_name(TSNode n, std::string_view name) {
    auto* existing = lookup(name);
    if (rules_.agreeing_writes && existing != nullptr) {
        write(existing->type, store_.unknown(), n, "assignment");
        return;
    }
    const auto& here = scopes_.back();
    const bool own = here.names.contains(name);
    const bool outer = rules_.style != Style::python || here.outer.contains(name);
    if (holds_anything() && (own || outer)) {
        if (existing != nullptr && !existing->annotated) {
            equal(existing->type, untyped(), n, "assignment");
        }
        for (auto& scope : existing == nullptr ? std::span<Scope>(scopes_) : std::span<Scope>{}) {
            scope.elsewhere.insert(name); // declared below
        }
    }
    if (!own) {
        declare(
            name,
            {.type = store_.unknown(), .annotated = true, .scheme = std::nullopt, .arity = kNoId});
    }
}

void Generator::overwrite_with(TSNode target, TermId value, bool declares, int depth) {
    const auto name = text(target);
    const auto& here = scopes_.back();
    const bool python = rules_.style == Style::python;
    given(name);
    if (here.names.contains(name) || here.outer.contains(name) ||
        (!python && (declares ? writes_var(target) : lookup(name) != nullptr))) {
        (void)bind_target(target, value, kNoId, false, false, depth + 1);
        return;
    }
    declare(name, {.type = value, .annotated = false, .scheme = std::nullopt, .arity = kNoId});
    new_variable(target, value, python || declares, false);
    site(target, SiteKind::name, value);
}

void Generator::overwrite_unknown(TSNode pattern, int depth) {
    if (too_deep(depth) || cancelled()) {
        incomplete_ = true;
        return;
    }
    const auto* r = rule(pattern);
    if (r != nullptr && r->role == Role::identifier) {
        if (!r->constant) { // `in String => name` matches String, and binds `name`
            overwrite_name(pattern, text(pattern));
            given(text(pattern));
        }
        return;
    }
    if (r != nullptr && r->role == Role::member) {
        bind_target(pattern, store_.unknown(), kNoId, false, false, depth + 1);
        return;
    }
    if (r != nullptr && (r->role == Role::call || (r->role == Role::index && holds_anything()))) {
        visit(pattern, depth + 1); // an element of what is read, no name's value
        return;
    }
    if (r != nullptr && r->role == Role::parameter && holds_anything()) {
        overwrite_unknown(field(pattern, r->name), depth + 1); // `[api = other] = all`
        visit(field(pattern, r->value), depth + 1);
        return;
    }
    if (const std::string_view type = ts_node_type(pattern);
        r == nullptr && holds_anything() && ts_node_named_child_count(pattern) == 0) {
        if (type.find("identifier") != std::string_view::npos && type != "property_identifier") {
            overwrite_name(pattern, text(pattern)); // `{ api } = all`; `api: other` names a member
        }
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

std::vector<TSNode> Generator::bound_names(TSNode n, RuleIndex::Binds binds) {
    using Binds = RuleIndex::Binds;
    std::vector<TSNode> out;
    if (binds == Binds::imports) {
        // What it binds alone: `pkg` of `import pkg.sub`, `m` of `import x as m`,
        // nothing of the `pkg` in `from pkg import f`.
        const auto from = field(n, "module_name");
        for (const auto c : named(n)) {
            if (ts_node_eq(c, from)) {
                continue;
            }
            const auto alias = field(c, "alias");
            const auto parts = named(c);
            out.push_back(!ts_node_is_null(alias) ? alias : parts.empty() ? c : parts.front());
        }
    } else if (binds == Binds::alone) {
        for (const auto c : named(n)) {
            if (const auto name = sole_name(c); !ts_node_is_null(name)) {
                out.push_back(name);
            }
        }
    } else if (binds == Binds::last && ts_node_is_null(field(n, "alias"))) {
        const auto parts = named(n);
        if (!parts.empty() && std::string_view(ts_node_type(parts.back())) == "identifier") {
            out.push_back(parts.back());
        }
    }
    return out;
}

bool Generator::rebinds(TSNode n, RuleIndex::Binds binds, int depth) {
    if (binds == RuleIndex::Binds::scope) {
        for (const auto name : named(n)) {
            scopes_.back().outer.insert(text(name));
            if (const auto* variable = lookup(text(name)); variable != nullptr) {
                site(name, SiteKind::name, variable->type);
            }
        }
        return true;
    }
    const auto names = bound_names(n, binds);
    if (names.empty()) {
        return false;
    }
    if (binds != RuleIndex::Binds::imports) {
        for (const auto name : names) {
            overwrite_name(name, text(name));
            given(text(name));
        }
        for (const auto c : named(n)) {
            const auto alone = sole_name(c);
            if (std::ranges::none_of(names, [&](TSNode name) {
                    return ts_node_eq(name, c) || ts_node_eq(name, alone);
                })) {
                visit(c, depth + 1);
            }
        }
        return true;
    }
    auto& here = scopes_.back();
    for (const auto bound : names) {
        const auto name = text(bound);
        given(name, kNoId, true);
        if (std::string_view(ts_node_type(bound)) == "wildcard_import") {
            for (auto i = here.variables; i < variables_.size(); ++i) {
                equal(variables_[i], untyped(), bound, "assignment"); // any may be one of its
            }
        } else if (here.names.contains(name)) {
            overwrite_name(bound, name);
        } else if (lookup(name) != nullptr) {
            declare_unknown(bound); // the function's own, whatever the file calls so
        } else {
            here.elsewhere.insert(name); // the resolver knows it, until it is assigned
        }
    }
    return true;
}

} // namespace ulsp::analysis::types::detail
