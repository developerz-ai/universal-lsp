// The names a block declares, known before any of it is read: its functions
// and types, and whether each is still that where it is read.
#include "generator.hpp"

#include <algorithm>
#include <optional>

namespace ulsp::analysis::types::detail {

std::string Generator::tag_name(TSNode name) const {
    return std::string(extract::kTag) + std::string(text(name));
}

TSNode Generator::class_name(TSNode n, const NodeRule& r) const {
    const auto name = field(n, r.name);
    const auto* a = rules_.style == Style::rust && !ts_node_is_null(name) ? annotation_rule(name)
                                                                         : nullptr;
    return a != nullptr && a->form == AnnotationForm::generic ? field(name, a->name) : name;
}

Sym Generator::declare_class(TSNode n, const NodeRule& r) {
    const auto name = class_name(n, r);
    // `struct node { ... }`, a type by that spelling; not the `T` of `typedef enum { ... } T;`.
    const bool tag = rules_.style == Style::c && annotation_rule(n) != nullptr;
    return declare_nominal(tag ? tag_name(name) : std::string(text(name)), ts_node_start_byte(name),
                           !ts_node_is_null(field(n, r.type_parameters)));
}

Sym Generator::declare_nominal(std::string_view spelling, std::uint32_t at, bool generic) {
    const bool own = generic && (spelling == rules_.array_type || spelling == rules_.promise_type);
    if (!rules_.nested_types.empty()) {
        return store_.intern(
            type_path(spelling, owners_.empty() ? std::string_view{} : owners_.back()));
    }
    if (rules_.style == Style::lua || (scopes_.size() == 1 && !own)) {
        return store_.intern(spelling);
    }
    auto& declarations = scopes_.back().nominals;
    if (const auto existing = declarations.find(spelling); existing != declarations.end()) {
        return existing->second; // reuse the hoisted identity; TS interfaces can merge
    }
    const auto scoped = store_.scoped_name(spelling, at);
    declarations.emplace(std::string(spelling), scoped);
    return scoped;
}

bool Generator::callable_companion(TSNode n, const NodeRule& r) {
    if (rules_.style != Style::kotlin) {
        return false;
    }
    for (const auto m : named(field(n, r.body))) {
        const auto* mr = rule(m); // `companion object { operator fun invoke() = ... }`
        if (mr == nullptr || mr->role != Role::class_ || !ts_node_is_null(field(m, mr->name))) {
            continue;
        }
        for (const auto body : named(m)) {
            for (const auto f : named(body)) {
                const auto* fr = rule(f);
                if (fr != nullptr && fr->role == Role::function &&
                    text(field(f, fr->name)) == "invoke") {
                    return true;
                }
            }
        }
    }
    return false;
}

bool Generator::required_module(TSNode n, const NodeRule& r) {
    if (rules_.style != Style::typescript || r.assign || scopes_.size() != 1) {
        return false;
    }
    const auto value = field(n, r.value);
    const auto* call = ts_node_is_null(value) ? nullptr : rule(value);
    return call != nullptr && call->role == Role::call &&
           text(field(value, call->callee)) == "require" && lookup("require") == nullptr;
}

StringMap<std::uint32_t> Generator::assigned_names(TSNode block) {
    StringMap<std::uint32_t> out;
    const auto add = [&](TSNode target) {
        if (const auto* r = rule(target); r != nullptr && r->role == Role::identifier) {
            auto& last = out[std::string(text(target))];
            last = std::max(last, ts_node_start_byte(target));
        }
    };
    std::vector<TSNode> pending = named(block);
    while (!pending.empty() && !cancelled()) {
        const auto n = pending.back();
        pending.pop_back();
        const auto* r = rule(n);
        const auto binds = index_.binds(n);
        if (binds != RuleIndex::Binds::none && (r == nullptr || r->role == Role::declares)) {
            for (const auto name : bound_names(n, binds)) {
                add(name); // `except ImportError: class Repo: ...`
            }
        }
        if (binds == RuleIndex::Binds::imports) {
            continue;
        }
        if (r == nullptr || r->role == Role::scope) {
            const auto inner = named(n);
            pending.insert(pending.end(), inner.begin(), inner.end());
        } else if (r->role == Role::binding) {
            add(field(n, r->name));
            for (const auto part : named(field(n, r->name))) {
                add(part); // `Repo, other = pair`
            }
        } else if (r->role == Role::declares) {
            add(field(n, r->name));
            const auto inner = named(n);
            pending.insert(pending.end(), inner.begin(), inner.end());
        }
    }
    return out;
}

void Generator::hoist(TSNode block, int depth, Assigned* assigned) {
    // Python: every block under try, except, else, finally, with, for, while
    // and if is its function's scope, however deep.
    const bool python = rules_.style == Style::python;
    if ((depth > 2 && !python) || rules_.self_calls) {
        return; // methods and constants are no names of a scope there
    }
    if (too_deep(depth) || cancelled()) {
        return; // no deeper than the walk reads
    }
    Assigned here{.block = block};
    auto& around = assigned == nullptr ? here : *assigned;
    // Where the block last binds the name otherwise, or nothing.
    const auto bound = [&](TSNode name) -> std::optional<std::uint32_t> {
        if (!python) {
            return std::nullopt; // a declared name is not assigned there
        }
        if (!around.names) {
            around.names = assigned_names(around.block);
        }
        const auto at = around.names->find(text(name));
        return at == around.names->end() ? std::nullopt : std::optional{at->second};
    };
    const auto seen = [&](TSNode name, TermId type) {
        return bound(name) ? store_.unknown() : type;
    };
    for (const auto c : named(block)) {
        const auto* r = rule(c);
        if (r == nullptr || (python && r->role == Role::declares)) {
            hoist(c, depth + 1, &around); // through wrappers: `export function f`
            continue;
        }
        const auto name = r->role == Role::class_ ? class_name(c, *r) : field(c, r->name);
        const auto* nr = rule(name);
        if (ts_node_is_null(name) || (nr != nullptr && nr->role == Role::member)) {
            continue;
        }
        if (r->role == Role::function && !ts_node_is_null(field(c, r->object))) {
            continue; // a method of its receiver's type, no name of this scope
        }
        const auto existing = scopes_.back().names.find(text(name));
        const bool known = existing != scopes_.back().names.end();
        if (r->role == Role::function && known) {
            existing->second.overloaded = existing->second.overloaded || existing->second.constant;
        } else if (r->role == Role::function) {
            // One level deeper than here: the function's own variables are
            // generalized when its body is done (named_function).
            declare(text(name), {.type = seen(name, store_.fresh_var(solver_.level() + 1)),
                                 .annotated = false,
                                 .scheme = std::nullopt,
                                 .arity = kNoId});
        } else if (r->role == Role::class_ && !alias(c, *r)) {
            if (rules_.style == Style::c) {
                (void)declare_class(c, *r); // a tag, no value: `stat()` is not `struct stat`
                continue;
            }
            const bool function = known && !existing->second.constant;
            const auto type = store_.statics(declare_class(c, *r));
            // `import other as Store` then `class Store`: the class from its
            // statement on, when nothing binds the name after it and it runs
            // whenever the block does.
            if (const auto last = bound(name);
                last && depth == 0 && *last < ts_node_start_byte(c)) {
                scopes_.back().rebinds.insert_or_assign(std::string(text(name)),
                                                        ts_node_start_byte(c));
            }
            declare(text(name), {.type = seen(name, type),
                                 .annotated = true,
                                 .scheme = std::nullopt,
                                 .arity = kNoId,
                                 .constant = true, // read in an isolated body too (PHP)
                                 .overloaded = function || callable_companion(c, *r)});
        }
    }
}

void Generator::hoist_types(std::span<const TSNode> members, int depth) {
    constexpr int kWrapped = 2; // Java's `enum_body_declarations`, Kotlin's `companion object`
    if (!classes_scope_types(rules_.style) || depth > kWrapped) {
        return;
    }
    for (const auto m : members) {
        const auto* r = rule(m);
        const auto name = r == nullptr ? TSNode{} : field(m, r->name);
        if (r == nullptr || (r->role == Role::class_ && ts_node_is_null(name))) {
            hoist_types(named(m), depth + 1);
            continue;
        }
        if (r->role != Role::class_ || alias(m, *r) || scopes_.back().names.contains(text(name))) {
            continue;
        }
        const auto type = store_.statics(declare_class(m, *r));
        declare(text(name), {.type = type,
                             .annotated = true,
                             .scheme = std::nullopt,
                             .arity = kNoId,
                             .constant = true,
                             .overloaded = callable_companion(m, *r)});
    }
}

} // namespace ulsp::analysis::types::detail
