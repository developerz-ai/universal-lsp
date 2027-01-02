// Methods declared outside their type: Go's `func (s *Store) Get()` and
// Kotlin's extensions.
#include "generator.hpp"

namespace ulsp::analysis::types::detail {

void Generator::find_extensions(TSNode root) {
    std::vector<TSNode> pending{root};
    while (!pending.empty() && !cancelled()) {
        const auto n = pending.back();
        pending.pop_back();
        // Every one, a local one in a body too: a read before it is generated
        // must already wait for it.
        for (const auto c : named(n)) {
            pending.push_back(c);
            const auto* r = rule(c);
            if (r != nullptr && r->role == Role::function &&
                !ts_node_is_null(field(c, r->object))) {
                const auto name = store_.intern(text(field(c, r->name)));
                solver_.extended(name);
                const auto receiver = named(field(c, r->object));
                const auto* ar = receiver.size() == 1 ? annotation_rule(receiver.front()) : nullptr;
                if (ar != nullptr && ar->form == AnnotationForm::optional) {
                    solver_.extends_null(name);
                }
            }
        }
    }
}

void Generator::receiver_method(TSNode n, const NodeRule& r, TSNode receiver, int depth) {
    const auto name = field(n, r.name);
    const auto parameters = named(receiver);
    const auto* pr = parameters.size() == 1 ? rule(parameters.front()) : nullptr;
    TermId self = store_.unknown();
    Sym klass = kNoId;
    TSNode instance{};
    std::vector<std::string> receiver_parameters;
    if (pr != nullptr && pr->role == Role::parameter) {
        instance = field(parameters.front(), pr->name);
        const auto type = annotation(field(parameters.front(), pr->annotation), depth + 1);
        const Term term = store_.term(type);
        if (term.kind == TermKind::nominal && term.count != 0) {
            // `(b *Box[T])`: the instance is unknown, and each name the
            // receiver's type is applied to is that type's parameter, never
            // a type of that name.
            auto applied = field(parameters.front(), pr->annotation);
            const NodeRule* ar = annotation_rule(applied);
            for (int hops = 0; hops < 4 && ar != nullptr && ar->form == AnnotationForm::wrapper;
                 ++hops) {
                const auto inner = named(applied);
                applied = inner.empty() ? TSNode{} : inner.front();
                ar = annotation_rule(applied);
            }
            std::vector<TSNode> pending =
                ar == nullptr ? std::vector<TSNode>{} : named(field(applied, ar->arguments));
            while (!pending.empty() && !cancelled()) {
                const auto node = pending.back();
                pending.pop_back();
                const auto inner = named(node);
                if (inner.empty()) {
                    receiver_parameters.emplace_back(text(node));
                }
                pending.insert(pending.end(), inner.begin(), inner.end());
            }
        }
        if (term.kind == TermKind::nominal && term.count == 0) {
            self = type;
            // The slot is written only for a type this file declares: a member
            // of a type from another file is the resolver's to find.
            const auto* declared = lookup(store_.name(term.name));
            if (declared != nullptr && declared->type == store_.statics(term.name)) {
                klass = term.name;
            }
        }
    }
    // Kotlin `fun Store.size()`: the instance is `this`.
    const bool go = pr != nullptr && pr->role == Role::parameter; // `func (T) Run()` too
    const bool extension =
        !go && parameters.size() == 1 && annotation_rule(parameters.front()) != nullptr;
    if (extension) {
        push_scope(field(n, r.type_parameters)); // `fun <T> T.also()`: no class `T`
        const auto type = annotation(parameters.front(), depth + 1);
        pop_scope();
        const Term term = store_.term(solver_.subject(type)); // `fun Store?.size()` too
        if (term.kind == TermKind::nominal && term.count == 0) {
            self = type;
            const auto* declared = lookup(store_.name(term.name));
            if (declared != nullptr && declared->type == store_.statics(term.name)) {
                klass = term.name;
            }
        }
        self_.push_back(self);
    }
    push_scope({});
    scopes_.back().rebound = extension;
    scopes_.back().function = go;
    for (const auto& parameter : receiver_parameters) {
        scopes_.back().type_params.insert_or_assign(parameter, store_.unknown());
    }
    if (const auto* ir = rule(instance); ir != nullptr && ir->role == Role::identifier) {
        declare(text(instance),
                {.type = self, .annotated = true, .scheme = std::nullopt, .arity = kNoId});
        site(instance, SiteKind::name, self);
    }
    TermId result = kNoId;
    const auto f = function(n, r, kNoId, depth, &result);
    pop_scope();
    if (extension) {
        self_.pop_back();
    }
    if (extension) {
        // Seen in the class it is written in, or everywhere; a local one (in a
        // function's body) only in that body, where it hides the others.
        if (klass != kNoId && fns_.empty()) {
            equal(solver_.extension(klass, store_.intern(text(name))), f, name,
                  "function.extension");
        } else if (klass != kNoId) {
            solver_.local_extension(klass, store_.intern(text(name)));
        }
    } else if (klass != kNoId) {
        const auto member = store_.intern(text(name));
        equal(slot(solver_, klass, member, false), f, name, "class.method");
        const auto [it, fresh] =
            checks_.methods.emplace(method_key(klass, false, member), last_arity_);
        if (!fresh) {
            it->second.known = false;
        }
    }
    site(name, SiteKind::name, f);
    site(name, SiteKind::def_type, result);
}

} // namespace ulsp::analysis::types::detail
