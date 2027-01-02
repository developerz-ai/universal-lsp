// Functions and classes: parameters, returns, let-generalization, class
// members.
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "arguments.hpp"
#include "generator.hpp"
#include "go_types.hpp"

#include <algorithm>
#include <array>

namespace ulsp::analysis::types::detail {

void Generator::named_function(TSNode n, const NodeRule& r, int depth) {
    const auto name = field(n, r.name);
    if (ts_node_is_null(name)) {
        (void)expr(n, depth);
        return;
    }
    if (const auto receiver = field(n, r.object); !ts_node_is_null(receiver)) {
        receiver_method(n, r, receiver, depth);
        return;
    }
    TermId result = kNoId;
    const auto* nr = rule(name);
    if (nr != nullptr && nr->role == Role::member &&
        !ts_node_is_null(field(name, nr->property))) { // not half-typed Ruby `def @x`
        // `function M.add()`, `function Account:deposit()`: a member write.
        const auto object_node = field(name, nr->object);
        const auto object = expr(object_node, depth + 1);
        const auto property = field(name, nr->property);
        const auto self = nr->method ? self_of(object_node, object) : kNoId;
        const auto f = function(n, r, self, depth, &result);
        solver_.add({.kind = ConstraintKind::member_write,
                     .a = object,
                     .b = f,
                     .member = store_.intern(text(property)),
                     .first = 0,
                     .count = 0,
                     .why = why(name, "function")});
        site(property, SiteKind::name, f);
        site(property, SiteKind::def_type, result);
        return;
    }
    if (rules_.self_calls) {
        unowned_method(n, r, depth);
        return;
    }
    if (nr == nullptr || nr->role != Role::identifier) {
        (void)function(n, r, kNoId, depth, &result); // an object-literal method
        return;
    }
    // C: `int find(const Row *row);` in front of it says what it gives, and of `row` nothing.
    const auto declared = scopes_.back().names.find(text(name));
    if (declared == scopes_.back().names.end() ||
        (index_.wrapping_declarators() && declared->second.annotated)) {
        declare(text(name), {.type = store_.fresh_var(solver_.level() + 1),
                             .annotated = false,
                             .scheme = std::nullopt,
                             .arity = kNoId});
    }
    const auto x = lookup(text(name))->type;
    const bool several = script() && lookup(text(name))->several;
    const auto f = function(n, r, kNoId, depth, &result);
    auto arity = last_arity_;
    const auto around = parse::parent_of(n);
    const bool decorated = rules_.style == Style::python && !ts_node_is_null(around) &&
                           std::string_view(ts_node_type(around)) == "decorated_definition";
    arity.known = arity.known && !decorated;
    // `@swap def make()`: the name is what `swap` gave. Of several signatures it is none, and what
    // each gives stays its own.
    equal(x, decorated || several ? store_.unknown() : f, name, "function");
    auto scheme = solver_.generalize(x);
    // The body may have declared names: look the binding up again.
    if (auto* again = lookup(text(name)); again != nullptr && again->type == x) {
        if (!scheme.quantified.empty()) {
            again->scheme = std::move(scheme);
        }
        // A second declaration (an overload signature) leaves the count open.
        if (again->arity == kNoId) {
            again->arity = declare_arity(arity);
        } else {
            checks_.functions[again->arity].known = false;
        }
    }
    site(name, SiteKind::name, decorated ? f : x); // the hover of the definition itself
    site(name, SiteKind::def_type,
         decorated && !provided_.provider(name) ? store_.unknown() : result);
}

bool Generator::yields(TSNode body) {
    // Most bodies never spell `yield`, and the walk below visits every node of
    // one. Skipping it spends no budget steps, so it can only let a file near
    // the limit finish.
    if (ts_node_is_null(body) || text(body).find("yield") == std::string_view::npos) {
        return false;
    }
    std::vector<TSNode> pending = named(body);
    while (!pending.empty() && !cancelled()) {
        const auto node = pending.back();
        pending.pop_back();
        const std::string_view type = ts_node_type(node);
        if (type == "yield" || type == "yield_expression") { // Python, PHP
            return true;
        }
        const auto* r = rule(node);
        const auto nested_body =
            r != nullptr && r->role == Role::function ? field(node, r->body) : TSNode{};
        for (const auto child : named(node)) {
            // Defaults are evaluated here, while the nested callable's body
            // (including a lambda body) runs in a separate frame.
            if (!ts_node_eq(child, nested_body)) {
                pending.push_back(child);
            }
        }
    }
    return false;
}

void Generator::return_value(TermId value, TSNode n) {
    auto& fn = fns_.back();
    fn.gives = true;
    if (fn.ignore_returns) {
        return;
    }
    if (fn.adopt_promise) {
        value = awaited(value, n, "return");
    }
    if (slot_index_.contains(fn.result)) {
        write(fn.result, value, n, "return");
    } else if (fn.annotated) {
        flows(value, fn.result, n, "return");
    } else if (script()) {
        fn.returned_at = fn.returned.empty() ? n : fn.returned_at;
        fn.returned.push_back(value);
    } else {
        equal(fn.result, value, n, "return");
    }
}

TermId Generator::function(TSNode n, const NodeRule& r, TermId self, int depth, TermId* result) {
    solver_.enter();
    solver_.enter_function();

    // PHP `function () use ($s, &$r)`: what an isolated body is given from
    // around it, read there. A name given by reference is the variable itself;
    // by value, a copy whose writes stay inside.
    struct Given {
        TSNode name;
        TermId value;
        std::optional<Binding> shared;
    };

    std::vector<Given> given;
    auto clauses = parse::children(r.isolated && rules_.style == Style::php ? n : TSNode{});
    for (auto it = clauses.begin(); it != clauses.end(); ++it) {
        const auto clause = *it;
        if (!ts_node_is_named(clause) || it.field() != nullptr || rule(clause) != nullptr) {
            continue;
        }
        for (const auto c : named(clause)) {
            const bool by_reference = rule(c) == nullptr; // `&$r`: its variable inside
            const auto parts = named(c);
            const auto name = by_reference ? (parts.empty() ? TSNode{} : parts.front()) : c;
            const auto* nr = ts_node_is_null(name) ? nullptr : rule(name);
            if (nr == nullptr || nr->role != Role::identifier) {
                continue;
            }
            const auto* outer = lookup(text(name));
            given.push_back({.name = name,
                             .value = identifier(name, *nr),
                             .shared = by_reference && outer != nullptr ? std::optional{*outer}
                                                                        : std::nullopt});
        }
    }
    const auto type_params = push_scope(field(n, r.type_parameters));
    scopes_.back().isolated = r.isolated;
    scopes_.back().function = scopes_.back().head = true;
    for (const auto& g : given) {
        if (g.shared) {
            declare(text(g.name), *g.shared);
        } else {
            (void)write_name(g.name, g.value, kNoId, false);
        }
    }
    std::vector<TermId> params;
    if (self != kNoId) {
        params.push_back(self);
        declare("self", {.type = self, .annotated = true, .scheme = std::nullopt, .arity = kNoId});
    }
    const auto [list, own] = parameter_list(n, r);
    parameters_of_ = n;
    auto passed = passed_; // to a parameter outside the list, where it has none
    if (passed == kNoId && script() && ts_node_is_null(list)) {
        passed = expected_.handed_to(n, 0, depth); // `{ run: ctx => ctx.db }`
    }
    const auto arity = parameters(list, params, depth, own);
    for (const auto c : r.parameters.empty() ? named(n) : std::vector<TSNode>{}) {
        if (const auto* cr = rule(c); cr != nullptr && cr->role == Role::declares) {
            visit(c, depth + 1); // a parameter proves nothing of what it is given (Ruby)
        }
    }
    receiver_first_ = kNoId; // a method without parameters leaves it to no one
    // A parameter spelled outside the list (`x => x`): no type, but declared,
    // so the body never reads an outer `x` instead, and counted. C#'s is the
    // list itself, which parameters() declared and counted already. The type a
    // function gives may be a bare name too, and is none (`Store make() { .. }`).
    auto counted = arity;
    for (const auto c : named(n)) {
        const auto* cr = rule(c);
        if (cr != nullptr && cr->role == Role::identifier && !ts_node_eq(c, list) &&
            std::ranges::none_of(
                std::array{&r.name, &r.body, &r.result, &r.object, &r.type_parameters},
                [&](const auto* place) { return ts_node_eq(c, field(n, *place)); })) {
            if (const auto type = std::exchange(passed, kNoId); type != kNoId && params.empty()) {
                declare_typed(c, type);
            } else {
                declare_unknown(c);
            }
            ++counted.min;
            ++counted.max;
        }
    }
    // `ret` is what the body returns; an `async` function's caller gets a
    // promise of it (TypeScript's Promise<T>, Python's Coroutine[T]).
    const auto note = field(n, r.result);
    const auto said = ts_node_is_null(note) ? documented(n, "return", depth) : kNoId;
    const bool annotated = !ts_node_is_null(note) || said != kNoId;
    const auto ret =
        rules_.agreeing_writes && !annotated ? open_slot() : store_.fresh_var(solver_.level());
    bool is_async = false;
    bool generator = false;
    // Modifiers come before the function's keyword: only a named child
    // ahead of the first token can hold one (Rust's `function_modifiers`).
    bool leading = true;
    for (const TSNode c : parse::children(n)) {
        if (!ts_node_is_named(c)) {
            leading = false;
            is_async = is_async || text(c) == "async";
            generator = generator || text(c) == "*";
        } else if (leading && rule(c) == nullptr) {
            for (const TSNode token : parse::children(c)) {
                is_async = is_async || (!ts_node_is_named(token) && text(token) == "async");
            }
        }
    }
    const auto body = field(n, r.body);
    const bool yielding =
        (rules_.style == Style::python || rules_.style == Style::php) && yields(body);
    generator = generator || yielding;
    bool wrap_async = is_async && !generator;
    const auto promise = rules_.promise_type.empty() ? kNoId : store_.intern(rules_.promise_type);
    const bool adopt_promise =
        wrap_async && rules_.promise_type == "Promise"; // `return p` waits for it
    const bool spelled_promise = adopt_promise || (wrap_async && rules_.style == Style::csharp);
    auto handed = ret; // what a framework hands on of it, if it does
    if (annotated) {
        auto declared = said != kNoId ? said : annotation(note, depth + 1);
        if (index_.wrapping_declarators()) { // C `int (*f(void))(int)`: what `f` gives
            const auto got = this->declared(raw_field(n, r.name), declared);
            declared = got.result == kNoId ? store_.unknown() : got.result;
        }
        // TypeScript and C# spell the promise (`Promise<T>`), Python and Rust the value.
        if (const auto& t = store_.term(declared);
            spelled_promise && t.kind == TermKind::nominal && t.name == promise && t.count == 1) {
            declared = store_.args(declared)[0];
        } else if (spelled_promise && !adopt_promise) {
            wrap_async = false; // C# `async ValueTask<T>`: what it says
        }
        equal(ret, declared, said != kNoId ? n : note, "result");
        handed = declared;
        GoTypes(*this).results(note, depth);
    }
    const bool provides = provided_.provider(field(n, r.name));
    const auto yielded = provides && yielding ? store_.fresh_var(solver_.level()) : kNoId;
    scopes_.back().head = false;
    fns_.push_back({.result = ret,
                    .annotated = annotated,
                    .adopt_promise = adopt_promise,
                    .ignore_returns = yielding,
                    .defined_at = ts_node_start_byte(n),
                    .yielded = yielded});
    const auto* br = rule(body);
    if (const auto only = br == nullptr ? TSNode{} : field(body, br->value);
        br != nullptr && br->role == Role::scope && !ts_node_is_null(only)) {
        return_value(expr(only, depth + 1), only); // Kotlin `fun f() = x`, its body `= x`
    } else if (br != nullptr && br->role == Role::scope) {
        push_scope({});
        hoist(body, 0);
        children(body, depth);
        pop_scope();
    } else if (!ts_node_is_null(body) && br != nullptr) {
        return_value(value(body, depth + 1), body); // `(x) => x + 1`, a Ruby body's last line
    } else {
        children(body, depth); // a body the rules do not name: still walked
    }
    const bool statements = !ts_node_is_null(body) && (br == nullptr || br->role == Role::scope);
    if (statements && slot_index_.contains(ret) && bare_return_null() && runs_off(body)) {
        return_value(nil(), body); // PHP: what runs off the end returns null
    }
    if (const auto& all = fns_.back().returned; all.size() == 1) {
        equal(ret, all.front(), fns_.back().returned_at, "return");
    } else if (!all.empty()) { // `if (!x) return null; return this.rows;`
        solver_.agree(all, ret, why(fns_.back().returned_at, "return"), true);
    }
    if (!annotated && !fns_.back().gives) {
        solver_.open_parameter(ret); // `raise NotImplementedError`: one below may give anything
    }
    fns_.pop_back();
    pop_scope();
    solver_.leave_function();
    solver_.leave();
    TermId out = generator && !annotated ? store_.unknown() : ret;
    if (wrap_async) {
        const std::vector<TermId> value{ret};
        out = promise == kNoId ? store_.unknown() : store_.nominal(promise, value);
    }
    if (result != nullptr) {
        *result = provides ? provided_.handed_on(handed, yielded, annotated) : out;
    }
    last_arity_ = counted;
    // Its own type parameters are others at each call: also at one above it, which is read before
    // it can be generalized.
    return solver_.method(params, out, type_params);
}

TermId Generator::declare_self(Sym klass) {
    if (rules_.self_name.empty()) {
        return store_.unknown();
    }
    // PHP: `self` is the class, `static` the one a method was called on. In a
    // trait (or an anonymous class) neither has a name this file knows.
    const auto unknown = store_.unknown();
    const bool known = klass != kNoId;
    const auto self = known ? store_.nominal(klass) : unknown;
    const auto late = known ? store_.nominal(solver_.self_type(klass)) : unknown;
    const auto name = [&](std::string_view spelled, TermId instance, TermId statics) {
        scopes_.back().type_params.insert_or_assign(std::string(spelled), instance);
        declare(spelled, {.type = statics,
                          .annotated = true,
                          .scheme = std::nullopt,
                          .arity = kNoId,
                          .constant = true});
    };
    name("self", self, known ? store_.statics(klass) : unknown);
    name("static", late, known ? store_.statics(solver_.self_type(klass)) : unknown);
    name("parent", unknown, unknown);
    return late;
}

void Generator::klass(TSNode n, const NodeRule& r, int depth) {
    const auto name = class_name(n, r);
    if (ts_node_is_null(name)) {
        on_other_self([&] { // `object : Run { ... }`
            declare_self(kNoId);
            children(n, depth);
        });
        return;
    }
    if (rules_.self_calls) {
        open_class(n, r, depth);
        return;
    }
    if (alias(n, r)) {
        if (index_.wrapping_declarators()) {
            visit(field(n, r.body), depth + 1); // C `typedef struct S { ... } T;`: S too
            if (const auto type = named_type(text(name), depth); type != kNoId) {
                site(name, SiteKind::def_type, type); // what T names, for other files
            }
        } else if (rules_.style == Style::rust) {
            alias_type(n, r, depth);
        } else if (script()) {
            unnamed_.of_alias(n, r, depth);
        }
        return;
    }
    const auto sym = declare_class(n, r);
    if (std::string_view(ts_node_type(n)) == "interface_declaration") {
        checks_.open_classes.insert(sym); // other files can augment an interface
    }
    (void)solver_.klass(sym);
    if (const auto rebind = scopes_.back().rebinds.find(text(name));
        rebind != scopes_.back().rebinds.end() && rebind->second == ts_node_start_byte(n)) {
        scopes_.back().names.at(std::string(text(name))).type = store_.statics(sym);
    } else if (rules_.style != Style::c && !type_alone(n) &&
               !scopes_.back().names.contains(text(name))) {
        // A C struct's tag is no value: `stat()` is not `struct stat`.
        declare(text(name), {.type = store_.statics(sym),
                             .annotated = true,
                             .scheme = std::nullopt,
                             .arity = kNoId,
                             .overloaded = callable_companion(n, r)});
    }
    site(name, SiteKind::name, store_.statics(sym));
    const auto params =
        push_scope(field(n, r.type_parameters),
                   r.assign ? impl_parameters(n, r, sym) : solver_.klass(sym).params);
    if (auto& info = solver_.klass(sym); info.params.empty() && !r.assign) {
        info.params = params; // a merged redeclaration keeps the first's
    }
    if (!r.extends.empty()) {
        scopes_.back().head = true;
        bases(n, r, sym, depth); // in the parameters' scope: `extends Box<T[]>`
        scopes_.back().head = false;
    }
    auto& info = solver_.klass(sym);
    // `self`, `this`: an object of the class or of one below it. What gives it gives that.
    const bool below = rules_.style == Style::python || script();
    const auto own = below ? solver_.self_type(sym) : sym;
    const auto self = rules_.self_name.empty() ? store_.nominal(own, info.params)
                                               : declare_self(r.mixin ? kNoId : sym);
    if (script()) { // `me(): this`
        scopes_.back().type_params.insert_or_assign("this", self);
    }
    if (!rules_.self_type.empty()) {
        // `Self`: the type in an annotation, the class in `Self::new()`. In a class that another
        // may extend it is maybe that one (Swift, but for a `struct` or an `enum`), and what a
        // trait's method gives of it is of the type it is called on (extract::kSelfType).
        const bool itself =
            r.operators.empty() || std::ranges::any_of(all(n), [&](const Child& c) {
                return std::ranges::find(r.operators, ts_node_type(c.node)) != r.operators.end();
            });
        const auto type = r.mixin ? store_.nominal(solver_.self_type(sym), info.params) : self;
        scopes_.back().type_params.insert_or_assign(rules_.self_type,
                                                    itself ? type : store_.unknown());
        declare(rules_.self_type, {.type = itself ? store_.statics(sym) : store_.unknown(),
                                   .annotated = true,
                                   .scheme = std::nullopt,
                                   .arity = kNoId});
    }
    auto body = field(n, r.body);
    if (!r.field.empty() && !ts_node_is_null(body) && ts_node_type(body) != r.field) {
        // Go `struct { ... }`: the members sit in a list under the body.
        for (const auto c : named(body)) {
            if (ts_node_type(c) == r.field) {
                body = c;
                break;
            }
        }
    }
    if (rules_.style == Style::c && unnamed_.untagged(body)) {
        body = field(body, rule(body)->body); // `typedef struct { ... } point;`
    }
    scopes_.back().members = true;
    scopes_.back().begins = ts_node_start_byte(ts_node_is_null(body) ? n : body);
    if ((index_.declarator_rows() || rules_.bare_members) && !solver_.klass(sym).bases.empty()) {
        scopes_.back().inherits = self;
    }
    const auto outer = std::exchange(header_, {});
    solver_.enter_class(sym);
    const auto members = unnamed_.own_members_of(body, sym, depth);
    hoist_types(members);
    header_members(n, r, sym, self, depth);
    declare_fields(members, sym);
    if (script()) {
        note_signatures(store_, solver_.klass(sym), members, source_);
    }
    const bool python = rules_.style == Style::python;
    for (std::size_t i = 0; python && i < members.size(); ++i) {
        const auto decorated = field(members[i], "definition");
        const auto each = ts_node_is_null(decorated) ? members[i] : decorated;
        if (parse::type_of(each) == "class_definition") {
            scopes_.back().below.insert(text(field(each, "name")));
        }
    }
    for (const auto m : members) {
        class_member(m, sym, self, depth + 1);
        if (!python) {
            continue;
        }
        // The statements below read what it binds by its name (Seen).
        const auto decorated = field(m, "definition");
        const auto does = ts_node_is_null(decorated) ? ts_node_named_child(m, 0) : decorated;
        const bool assigns =
            parse::type_of(does) == "assignment" && !ts_node_is_null(field(does, "right"));
        const auto bound = assigns ? field(does, "left")
                                   : field(ts_node_is_null(decorated) ? m : decorated, "name");
        if (parse::type_of(bound) != "identifier" ||
            (!assigns && scopes_.back().names.contains(text(bound)))) {
            continue;
        }
        declare(text(bound), {.type = store_.unknown(),
                              .annotated = true,
                              .scheme = std::nullopt,
                              .arity = kNoId,
                              .attribute_of = assigns ? store_.statics(sym) : kNoId});
    }
    solver_.leave_class();
    header_ = outer;
    pop_scope();
}

} // namespace ulsp::analysis::types::detail
