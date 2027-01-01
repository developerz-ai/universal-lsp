#include "expected.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "arguments.hpp"
#include "generator.hpp"

#include <cstddef>

namespace ulsp::analysis::types::detail {
namespace {

/// Nodes a type is looked for through, `({ ... } as const) satisfies Clock`, and literals one
/// inside another whose types are not known yet.
constexpr int kMostAround = 16;

using parse::type_of;

/// `run(0)`: what parameter 0 of `run` takes (extract::Taken).
std::string takes(std::string_view function, std::ptrdiff_t parameter) {
    return std::string(function) + '(' + std::to_string(parameter) + ')';
}

/// `'(0)`: what the function, which the type is, is called with first (extract::calls_with).
std::string called_with(std::ptrdiff_t parameter) {
    return extract::kSyntaxStep + takes({}, parameter);
}

} // namespace

void Expected::written_as(TSNode n, const NodeRule& r, int depth) {
    const auto type = written_for(n, depth);
    if (type == kNoId) {
        return;
    }
    for (const auto c : walk_->named(n)) {
        const auto* cr = walk_->rule(c);
        const bool entry = type_of(c) == r.field;
        const auto name = entry                                         ? walk_->field(c, r.key)
                          : cr != nullptr && cr->role == Role::function ? walk_->field(c, cr->name)
                          : type_of(c) == r.shorthand                   ? c
                                                                        : TSNode{};
        const auto* vr = entry ? walk_->rule(walk_->field(c, r.value)) : cr;
        if (ts_node_is_null(name)) {
            continue;
        }
        if (vr != nullptr && vr->role == Role::function) { // a definition of its own
            implemented_.push_back(
                {.name = {.begin = ts_node_start_byte(name), .end = ts_node_end_byte(name)},
                 .type = type});
        } else {
            walk_->site(name, SiteKind::receiver, type);
        }
    }
}

TermId Expected::as_said(TermId of, std::string_view step, TSNode at, TSNode call) {
    const auto out = walk_->store_.fresh_var(walk_->solver_.level());
    const auto read =
        walk_->solver_.add_read(of, walk_->store_.intern(step), out, walk_->why(at, "expected"));
    if (!ts_node_is_null(call)) {
        walk_->store_.passed().calls(read, call, {});
    }
    return out;
}

TermId Expected::read(TermId of, std::string_view step, TSNode at, TSNode call) {
    return present(as_said(of, step, at, call), at);
}

TermId Expected::present(TermId type, TSNode at) {
    return walk_->narrowed(type, Narrow::present, at, "expected");
}

TermId Expected::written_for(TSNode literal, int depth, int around) {
    if (const auto known = written_for_.find(literal.id); known != written_for_.end()) {
        return known->second;
    }
    const auto type = around < kMostAround ? look_around(literal, depth, around) : kNoId;
    written_for_.insert_or_assign(literal.id, type);
    return type;
}

TermId Expected::look_around(TSNode n, int depth, int around) {
    const auto literal = n;
    const auto said = [&](TSNode note) {
        return ts_node_is_null(note) ? kNoId : present(walk_->annotation(note, depth + 1), literal);
    };
    const auto returned = [&] {
        return walk_->fns_.empty() || !walk_->fns_.back().annotated
                   ? kNoId
                   : present(walk_->fns_.back().result, literal);
    };
    for (int up = 0; up < kMostAround; ++up) {
        const auto outer = parse::parent_of(n);
        if (ts_node_is_null(outer)) {
            return kNoId;
        }
        const auto* r = walk_->rule(outer);
        if (r == nullptr) { // an entry of an object around it, or a list of arguments
            const auto holder = parse::parent_of(outer);
            const auto* hr = ts_node_is_null(holder) ? nullptr : walk_->rule(holder);
            if (hr == nullptr || hr->role != Role::record || type_of(outer) != hr->field) {
                return hr == nullptr ? kNoId : taken_by(outer, n);
            }
            const auto key = walk_->field(outer, hr->key);
            const auto on = type_of(key) == "property_identifier"
                                ? written_for(holder, depth, around + 1)
                                : kNoId; // a computed one, or one no path can hold
            return on == kNoId ? kNoId : read(on, walk_->text(key), literal);
        }
        switch (r->role) {
        case Role::transparent: // `{ ... } satisfies Clock`
            for (const auto c : walk_->named(outer)) {
                if (walk_->annotation_rule(c) != nullptr && !ts_node_eq(c, n)) {
                    return said(c);
                }
            }
            break;
        case Role::cast:
            if (const auto parts = walk_->named(outer); parts.size() > 1) {
                return said(parts.back());
            }
            break; // `as const`
        case Role::binding:
            if (r->assign) { // `app.clock = { ... }`
                return ts_node_eq(walk_->field(outer, r->value), n) && walk_->rules_.closed_classes
                           ? held_in(walk_->field(outer, r->name))
                           : kNoId;
            }
            return said(walk_->field(outer, r->annotation));
        case Role::field:
        case Role::parameter:
            return said(walk_->field(outer, r->annotation));
        case Role::return_:
            return returned();
        case Role::function: // `(): Clock => ({ ... })`
            return ts_node_eq(walk_->field(outer, r->body), n) ? returned() : kNoId;
        case Role::array: {
            const auto on = written_for(outer, depth, around + 1);
            if (on == kNoId) {
                return kNoId;
            }
            // One for all it holds: a table of ten thousand rows is written this way.
            const auto [held, fresh] = held_by_.try_emplace(outer.id, kNoId);
            if (fresh) {
                held->second = present(walk_->element_of(on, outer, kIndexStep), outer);
            }
            return held->second;
        }
        default:
            return kNoId;
        }
        n = outer;
    }
    return kNoId;
}

TermId Expected::taken_by(TSNode arguments, TSNode n) {
    const auto call = parse::parent_of(arguments);
    const auto* r = walk_->rule(call);
    if ((r->role != Role::call && r->role != Role::construct) ||
        !ts_node_eq(walk_->field(call, r->arguments), arguments)) {
        return kNoId;
    }
    if (listed_.insert(arguments.id).second) { // once for all of them: a seed file gives thousands
        std::ptrdiff_t place = 0;
        for (const auto given : walk_->named(arguments)) {
            if (type_of(given) == "spread_element") {
                break; // which one the next is, only the values say
            }
            places_.emplace(given.id, place++);
        }
    }
    const auto at = places_.find(n.id);
    if (at == places_.end()) {
        return kNoId;
    }
    const auto parameter = at->second;
    const auto callee = walk_->field(call, r->callee);
    const auto* cr = walk_->rule(callee);
    if (cr == nullptr) {
        return kNoId;
    }
    auto* bound = cr->role == Role::identifier ? walk_->lookup(walk_->text(callee)) : nullptr;
    if (r->role == Role::construct) {
        const auto known = bound == nullptr
                               ? walk_->store_.nominal(walk_->store_.intern(walk_->text(callee)))
                               : walk_->store_.shallow(bound->type);
        const auto& t = walk_->store_.term(known);
        if (cr->role != Role::identifier || (bound != nullptr && t.kind != TermKind::statics)) {
            return kNoId;
        }
        return read(walk_->store_.nominal(t.name), takes("constructor", parameter), n);
    }
    if (cr->role == Role::identifier && (bound == nullptr || bound->function())) {
        const auto taken = walk_->store_.nominal(parameter_of(callee, bound, parameter));
        return called_as(walk_->solver_, taken, call, {}, walk_->why(n, "expected"));
    }
    if (cr->role == Role::identifier && walk_->rules_.closed_classes) {
        return read(bound->type, called_with(parameter), n); // what a variable holds is called
    }
    if (cr->role != Role::member || calling_.empty() || !ts_node_eq(calling_.back().first, call) ||
        calling_.back().second == kNoId) {
        return kNoId;
    }
    return read(calling_.back().second,
                takes(walk_->text(walk_->field(callee, cr->property)), parameter), n, call);
}

Sym Expected::parameter_of(TSNode callee, Binding* bound, std::ptrdiff_t parameter) {
    auto& store = walk_->store_;
    const auto name = takes(walk_->text(callee), parameter);
    const auto& file = walk_->scopes_.front().names;
    const auto top = file.find(walk_->text(callee));
    if (bound == nullptr || (top != file.end() && &top->second == bound)) {
        return store.intern(name); // the file's or another's, which most places see by the name
    }
    // `run` of one function is no `run` of the next. All calls of it say the same of it.
    bound->called = bound->called == kNoId ? ts_node_start_byte(callee) : bound->called;
    return store.scoped_name(name, bound->called);
}

TermId Expected::handed_to(TSNode function, std::size_t at, int depth) {
    if (ts_node_is_null(function)) {
        return kNoId;
    }
    auto name = walk_->field(function, "name"); // `{ run(ctx) {} }`
    auto object = parse::parent_of(function);
    if (type_of(object) == "pair") {
        name = walk_->field(object, "key"); // `{ run: (ctx) => {} }`
        object = parse::parent_of(object);
    }
    const auto* r = ts_node_is_null(object) ? nullptr : walk_->rule(object);
    const auto place = static_cast<std::ptrdiff_t>(at);
    if (r != nullptr && r->role == Role::record && type_of(name) == "property_identifier") {
        const auto type = written_for(object, depth);
        return type == kNoId ? kNoId : read(type, takes(walk_->text(name), place), function);
    }
    if (!walk_->rules_.closed_classes) {
        return kNoId; // JavaScript: nothing says what a function is called with
    }
    // `app.failed = (c) => { ... }`: by the member, whose type may have no name. The function is
    // the member's too, so `c` may be null where that says so: without it the two types differ.
    const auto outer = parse::parent_of(function);
    if (const auto* set = ts_node_is_null(outer) ? nullptr : walk_->rule(outer);
        set != nullptr && set->role == Role::binding && set->assign) {
        const auto place_of = walk_->field(outer, set->name);
        const auto* pr = ts_node_is_null(place_of) ? nullptr : walk_->rule(place_of);
        if (pr != nullptr && pr->role == Role::member) {
            const auto on = held_in(walk_->field(place_of, pr->object));
            const auto member = walk_->text(walk_->field(place_of, pr->property));
            return on == kNoId ? kNoId : as_said(on, takes(member, place), function);
        }
    }
    const auto type = written_for(function, depth);
    return type == kNoId ? kNoId : read(type, called_with(place), function);
}

TermId Expected::held_in(TSNode place, int depth) {
    const auto* r = ts_node_is_null(place) || depth > kMostAround ? nullptr : walk_->rule(place);
    if (r == nullptr) {
        return kNoId;
    }
    if (r->role == Role::self) {
        return walk_->self_.empty() ? kNoId : walk_->self_.back();
    }
    if (r->role == Role::identifier) {
        const auto* bound = walk_->lookup(walk_->text(place));
        return bound == nullptr ? kNoId : bound->type;
    }
    if (r->role == Role::transparent) { // `this.view!.failed`
        const auto inner = walk_->named(place);
        return inner.empty() ? kNoId : held_in(inner.front(), depth + 1);
    }
    if (r->role != Role::member) {
        return kNoId;
    }
    const auto on = held_in(walk_->field(place, r->object), depth + 1);
    return on == kNoId ? kNoId : read(on, walk_->text(walk_->field(place, r->property)), place);
}

} // namespace ulsp::analysis::types::detail
