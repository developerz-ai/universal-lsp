#include "unnamed_types.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/parse/node_parts.hpp"
#include "arguments.hpp"
#include "generator.hpp"

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>

namespace ulsp::analysis::types::detail {
namespace {

using parse::type_of;

/// `scene` of `"scene"`: a member that a path can hold.
std::string_view member_named(std::string_view literal) {
    if (literal.size() < 3 || (literal.front() != '"' && literal.front() != '\'') ||
        literal.back() != literal.front()) {
        return {};
    }
    literal = literal.substr(1, literal.size() - 2);
    const bool plain = std::ranges::all_of(literal, [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '$';
    });
    return plain ? literal : std::string_view{};
}

} // namespace

TermId UnnamedTypes::read(TSNode n, int depth) {
    const auto kind = type_of(n);
    if (kind == "function_type") {
        of_function(n, depth);
    }
    if (kind == "this_type") {
        const auto self = walk_->named_type("this", depth);
        return self == kNoId ? walk_->store_.unknown() : self;
    }
    return kind == "object_type"   ? in_place(n, depth)
           : kind == "lookup_type" ? member_of(n, depth)
                                   : walk_->store_.unknown();
}

void UnnamedTypes::of_function(TSNode n, int depth) {
    walk_->push_scope(walk_->field(n, "type_parameters"));
    for (const auto parameter : walk_->named(walk_->field(n, "parameters"))) {
        (void)walk_->annotation(walk_->field(parameter, "type"), depth + 1);
    }
    (void)walk_->annotation(walk_->field(n, "return_type"), depth + 1);
    walk_->pop_scope();
}

TermId UnnamedTypes::in_place(TSNode n, int depth) {
    auto& walk = *walk_;
    if (const auto known = in_place_.find(n.id); known != in_place_.end()) {
        return known->second;
    }
    const auto members = walk.named(n);
    const auto are = [&](std::string_view kind) {
        return std::ranges::any_of(members, [&](TSNode m) { return type_of(m) == kind; });
    };
    // `{ [id: string]: Row }` has any member, and `{ (c: Ctx): void; name: string }` is called.
    if (!(are("property_signature") || are("method_signature") || are("construct_signature")) ||
        are("call_signature")) {
        in_place_.emplace(n.id, walk.store_.unknown());
        return walk.store_.unknown();
    }
    return class_at(n, members, depth);
}

bool UnnamedTypes::untagged(TSNode n) const {
    const auto* r = ts_node_is_null(n) ? nullptr : walk_->rule(n);
    return r != nullptr && r->role == Role::class_ && ts_node_is_null(walk_->field(n, r->name)) &&
           !ts_node_is_null(walk_->field(n, r->body));
}

TermId UnnamedTypes::struct_in_place(TSNode n, int depth) {
    if (!untagged(n)) {
        return walk_->store_.unknown();
    }
    // By its braces: the field that it is the type of begins where the struct does, and is none of
    // its members.
    const auto body = walk_->field(n, walk_->rule(n)->body);
    const auto known = in_place_.find(body.id);
    return known != in_place_.end() ? known->second : class_at(body, walk_->named(body), depth);
}

TermId UnnamedTypes::class_at(TSNode n, std::span<const TSNode> members, int depth) {
    auto& walk = *walk_;
    const auto begin = ts_node_start_byte(n);
    const auto klass = walk.store_.scoped_name(
        extract::spelled_in_place(begin, ts_node_end_byte(n) - begin), begin);
    const auto type = walk.store_.nominal(klass);
    in_place_.emplace(n.id, type);
    (void)walk.solver_.klass(klass);
    walk.checks_.open_classes.insert(klass); // `"at" in x` shows that it has one more
    // It is one type for every call of the function around it, and what is `T` in it another in
    // each: such a member has no type.
    StringMap<TermId> free;
    for (const auto& scope : walk.scopes_) {
        for (const auto& [name, bound] : scope.type_params) {
            const bool open = walk.store_.term(walk.store_.shallow(bound)).kind == TermKind::var;
            free.insert_or_assign(name, open ? walk.store_.unknown() : bound);
        }
    }
    walk.push_scope({});
    walk.scopes_.back().type_params = std::move(free);
    walk.solver_.enter_class(klass);
    for (const auto method : walk.script() ? several_signatures(members, walk.source_)
                                           : std::vector<std::string_view>{}) {
        walk.solver_.klass(klass).several.insert(walk.store_.intern(method));
    }
    for (const auto m : members) {
        walk.class_member(m, klass, type, depth + 1);
        if (type_of(m) == "construct_signature") { // no member, and what a hover shows of it
            const auto takes =
                walk.named(walk.field(m, "parameters")).empty() ? "new ()" : "new (…)";
            const auto made = walk.annotation(walk.field(m, "type"), depth + 1);
            walk.solver_.klass(klass).members.emplace(walk.store_.intern(takes), made);
        }
    }
    walk.solver_.leave_class();
    walk.pop_scope();
    return type;
}

TermId UnnamedTypes::member_of(TSNode n, int depth) {
    auto& walk = *walk_;
    const auto parts = walk.named(n);
    if (parts.size() != 2) {
        return walk.store_.unknown();
    }
    const auto of = walk.annotation(parts.front(), depth + 1);
    const bool parameter = std::ranges::any_of(walk.scopes_, [&](const Scope& scope) {
        return std::ranges::any_of(scope.type_params,
                                   [&](const auto& each) { return each.second == of; });
    });
    if (parameter || of == walk.store_.unknown()) {
        return walk.store_.unknown(); // `T["id"]`: another one in every call
    }
    const auto index = walk.text(parts.back());
    if (index == "number") { // `Rows[number]`
        return walk.element_of(of, n, kIndexStep);
    }
    const auto member = member_named(index);
    if (member.empty()) {
        return walk.store_.unknown();
    }
    const auto out = walk.store_.fresh_var(0); // as a member's, it is no function's to generalize
    walk.solver_.add_read(of, walk.store_.intern(member), out, walk.why(n, "annotation.member"));
    return out;
}

/// What a call of `function`, which the resolver knows, gives whatever it passes.
static TermId made_by_any(TypeStore& store, std::string_view function) {
    const auto made = store.external(store.intern(function));
    store.passed().gives_any(made);
    return made;
}

TermId UnnamedTypes::worked_out(std::string_view name, TSNode arguments, int depth) {
    auto& walk = *walk_;
    const bool instance = name == "InstanceType";
    if ((!instance && name != "ReturnType") || walk.named_type(name, depth) != kNoId) {
        return kNoId;
    }
    const auto given = walk.named(arguments);
    const auto of = given.size() == 1 && type_of(given.front()) == "type_query"
                        ? walk.named(given.front())
                        : std::vector<TSNode>{};
    if (of.size() != 1 || type_of(of.front()) != "identifier") {
        return walk.store_.unknown(); // `ReturnType<Make>`, `ReturnType<typeof shop.make>`
    }
    const auto value = walk.text(of.front());
    const auto* bound = walk.lookup(value);
    if (instance) {
        const auto held = bound == nullptr ? kNoId : walk.store_.shallow(bound->type);
        if (held == kNoId) {
            return walk.store_.nominal(walk.store_.intern(value)); // a class of another file
        }
        const auto& t = walk.store_.term(held);
        return t.kind == TermKind::statics ? walk.store_.nominal(t.name) : walk.store_.unknown();
    }
    // What calling it gives, which its own file says; a variable of the name is no such function.
    return bound == nullptr || bound->function() ? made_by_any(walk.store_, value)
                                                 : walk.store_.unknown();
}

TermId UnnamedTypes::quoted(TSNode string, int depth) {
    if (!quoted_) {
        quoted_.emplace(walk_->source_);
    }
    const auto type = quoted_->in(string);
    return ts_node_is_null(type) ? walk_->store_.unknown() : walk_->annotation(type, depth + 1);
}

void UnnamedTypes::of_alias(TSNode n, const NodeRule& r, int depth) {
    auto& walk = *walk_;
    const auto body = walk.field(n, r.body);
    const auto* form = walk.annotation_rule(body);
    if (form == nullptr || form->form == AnnotationForm::named ||
        form->form == AnnotationForm::primitive || form->form == AnnotationForm::literal) {
        return; // nothing is written in place
    }
    walk.push_scope(walk.field(n, r.type_parameters));
    (void)walk.annotation(body, depth + 1);
    walk.pop_scope();
}

} // namespace ulsp::analysis::types::detail
