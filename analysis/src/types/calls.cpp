// Calls, `new`, `await` and indexing: decided once their subject has a shape (solver.hpp).
#include "analysis/extract/type_hints.hpp"
#include "analysis/types/solver.hpp"

#include <algorithm>
#include <array>
#include <iterator>

namespace ulsp::analysis::types {

/// As many types with parts of their own are looked into for a `self`, of one that is read: two
/// parts that are one type, twenty deep, are a million.
constexpr int kMostSeen = 64;

TermId Solver::seen_from(std::uint32_t call, TermId result) {
    const auto on = receivers_.find(call);
    return on == receivers_.end() ? result : seen_on(on->second, result);
}

TermId Solver::seen_on(TermId object, TermId result) {
    int left = kMostSeen;
    return seen_on(object, result, left);
}

TermId Solver::seen_on(TermId object, TermId result, int& left) {
    const auto shape = store_.shallow(result);
    const Term self = store_.term(shape);
    if (self.kind == TermKind::var && told_ && below(object)) {
        return store_.unknown(); // late_self
    }
    const bool nominal = self.kind == TermKind::nominal;
    if (!nominal || !is_self(self.name)) {
        // `?static`; what an `async` function gives, `[this]`, `{ it: this }`, `() => this`, and
        // `this.me()` where a base in another file has `me`. A function's scheme is seen at its
        // call.
        const bool holds = nominal || self.kind == TermKind::record ||
                           self.kind == TermKind::foreign ||
                           (self.kind == TermKind::function && self.name == 0);
        if (self.count == 0 || (self.kind != TermKind::union_ && !(builtins_.own_self && holds))) {
            return result;
        }
        if (left-- <= 0) {
            return store_.unknown(); // it may hold one, and of whom is not told
        }
        std::vector<TermId> members; // a copy only where one changes: every read comes here
        for (std::uint32_t i = 0; i < self.count; ++i) {
            if (!step()) {
                return store_.unknown();
            }
            const auto had = store_.args(shape);
            const auto seen = seen_on(object, had[i], left);
            if (members.empty() && seen != store_.args(shape)[i]) {
                const auto all = store_.args(shape);
                members.assign(all.begin(), all.end());
            }
            if (!members.empty()) {
                members[i] = seen;
            }
        }
        return members.empty() ? result : store_.with_args(shape, members);
    }
    const auto on = subject(object);
    const Term receiver = store_.term(on);
    if (receiver.kind == TermKind::statics) {
        return store_.nominal(receiver.name); // `def self.build = new`
    }
    if (receiver.kind != TermKind::nominal) {
        return store_.unknown();
    }
    if (builtins_.own_self && !descends(real(receiver.name), real(self.name), 0)) {
        const auto args = store_.args(shape); // `box.held`, where a Repo wrote `box.held = self`
        return store_.nominal(real(self.name), std::vector<TermId>(args.begin(), args.end()));
    }
    return on;
}

bool Solver::below(TermId object) {
    const Term& on = store_.term(subject(object));
    const auto* info = on.kind == TermKind::nominal ? find_class(real(on.name)) : nullptr;
    return info != nullptr && !info->bases.empty();
}

bool Solver::late_self(TermId object, TermId result, std::uint32_t index) {
    if (told_ || !builtins_.own_self || builtins_.python_mro || !below(object)) {
        return false;
    }
    stack_.assign(1, result);
    for (int left = kMostSeen; !stack_.empty() && left > 0; --left) {
        const auto t = store_.shallow(stack_.back());
        stack_.pop_back();
        const Term& term = store_.term(t);
        if (term.kind == TermKind::var) {
            late_.push_back(index);
            return true;
        }
        const auto args = store_.args(t);
        // What a function takes is nothing that it gives.
        stack_.insert(stack_.end(),
                      term.kind == TermKind::function ? std::prev(args.end()) : args.begin(),
                      args.end());
    }
    return false;
}

bool Solver::open(TermId result) {
    auto shape = store_.shallow(result);
    while (builtins_.copies && store_.term(shape).kind == TermKind::nominal &&
           store_.term(shape).name == builtins_.promise && store_.term(shape).count == 1) {
        if (!step()) {
            return true; // nothing more is told
        }
        shape = store_.shallow(store_.args(shape).front());
    }
    return store_.term(shape).kind == TermKind::var || (builtins_.python_mro && null_like(shape));
}

TermId Solver::apart(TermId list) {
    // `const b = [a]; const c = [b]; ...`: a list in a list is as deep as the file is long, so
    // inwards in a loop, a step each, and out again.
    std::vector<TermId> around;
    for (;;) {
        const Term t = store_.term(list);
        if (t.kind != TermKind::nominal || t.name != builtins_.array || t.count != 1) {
            break;
        }
        const auto element = store_.args(list).front();
        const Term held = store_.term(element);
        const auto shape = store_.shallow(element);
        // Of one that holds anything a read says nothing (Doubts::elements); one with no shape yet
        // gets it from whoever has one.
        if (held.kind != TermKind::var || doubts_.elements.contains(held.name) ||
            shape == store_.unknown() || store_.term(shape).kind == TermKind::var || !step()) {
            break;
        }
        around.push_back(list);
        list = shape;
    }
    for (; !around.empty(); around.pop_back()) {
        const auto element = store_.args(around.back()).front();
        const auto own = store_.fresh_var(level_);
        bind(store_.term(own).name, list,
             store_.var(store_.find(store_.term(element).name)).reason);
        doubts_.parts.emplace_back(element, own);
        list = store_.with_args(around.back(), std::array{own});
    }
    return list;
}

bool Solver::give(const Constraint& c, std::uint32_t index, TermId result) {
    // A copy: what else the variable is given that holds it, `row = self.find()` and then
    // `row = Row()`, is no type of the function, nor of what another caller has of it.
    const bool copied = builtins_.copies;
    if (open(result) && !generic_reads_ && (copied || receivers_.contains(index))) {
        return false; // it may be `self`: what it is decides what the call gives
    }
    const bool own = own_members_.contains(c.a); // whose `self` is the object already
    if (const auto on = receivers_.find(index);
        !own && on != receivers_.end() && late_self(on->second, result, index)) {
        return false;
    }
    const auto copy = copied ? apart(store_.shallow(result)) : result;
    const auto given = own ? copy : seen_from(index, copy);
    unify(c.b, given, index);
    if (given != result) {
        doubts_.told[index] = result; // what it rests on is the function's own
    }
    return true;
}

bool Solver::descends(Sym klass, Sym from, int depth) {
    if (klass == from) {
        return true;
    }
    const auto* info = find_class(klass);
    return info != nullptr && depth < kMaxBaseDepth && step() &&
           std::ranges::any_of(info->bases,
                               [&](Sym base) { return descends(base, from, depth + 1); });
}

Solver::Constructor Solver::own_constructor(Sym klass) {
    for (int depth = 0; depth <= kMaxBaseDepth; ++depth) {
        searched_class(klass, builtins_.constructor);
        const auto* info = find_class(klass);
        if (info == nullptr) {
            return {};
        }
        if (const auto it = info->statics.find(builtins_.constructor); it != info->statics.end()) {
            wakeup_.touched_terms.push_back(it->second);
            return {.own = it->second};
        }
        if (info->singleton_elsewhere) {
            return {.elsewhere = true};
        }
        if (info->superclass_unknown) {
            return {.unknown = true};
        }
        if (info->superclass_elsewhere) {
            return {.elsewhere = true};
        }
        klass = info->superclass;
    }
    // A class past the search may define a `new` of its own.
    return find_class(klass) == nullptr ? Constructor{} : Constructor{.unknown = true};
}

TermId Solver::made_elsewhere(Sym klass, TermId itself) {
    const auto made = builtins_.constructor != kNoId ? builtins_.constructor
                      : builtins_.python_mro         ? store_.intern("__new__")
                                                     : kNoId;
    if (made == kNoId) {
        return store_.nominal(klass); // `new C()`: the language makes a C
    }
    // `~.`: where the class has no constructor of its own, an instance of it.
    const auto step = std::string(store_.name(made)) + "()~" + std::string(kClassItself);
    return foreign(itself, store_.intern(step));
}

bool Solver::made_by_metaclass(Sym klass) {
    // `searched_` then holds every class above it that this file declares.
    (void)member_owner(klass, kNoId, false);
    std::vector<Sym> metaclasses;
    for (const auto& [name, depth] : searched_) {
        if (const auto* info = find_class(name); info != nullptr && info->metaclass != kNoId) {
            metaclasses.push_back(info->metaclass);
        }
    }
    // `type` makes an instance the way `__new__` says; another file's
    // metaclass may define `__call__`, which decides before `__new__` runs.
    const auto call = store_.intern("__call__");
    const auto type = store_.intern("type");
    return std::ranges::any_of(metaclasses, [&](Sym meta) {
        return meta != type &&
               (find_class(meta) == nullptr || member_owner(meta, call, false) != kNoId);
    });
}

TermId Solver::instance(Sym klass, const Constraint& c) {
    const auto it = classes_.find(klass);
    if (it == classes_.end() || it->second.params.empty()) {
        return store_.nominal(klass);
    }
    // `new Box<Store>()`: the type arguments given; `new Box()`: fresh ones.
    std::vector<TermId> args;
    for (std::size_t i = 0; i < it->second.params.size(); ++i) {
        args.push_back(c.count == it->second.params.size() ? call_args_[c.first + i]
                                                           : store_.fresh_var(level_));
    }
    return store_.nominal(klass, args);
}

TermId Solver::javascript_awaited(TermId value, int depth) {
    constexpr int max_depth = 64;
    if (depth >= max_depth || !step()) {
        return store_.unknown();
    }
    const auto resolved = store_.shallow(value);
    const auto shape = store_.term(resolved);
    if (shape.kind == TermKind::var) {
        return kNoId; // resolve after the input has a shape
    }
    if (shape.kind == TermKind::union_) {
        const auto args = store_.args(resolved);
        const std::vector<TermId> inputs(args.begin(), args.end());
        std::vector<TermId> output;
        for (const auto input : inputs) {
            const auto awaited = javascript_awaited(input, depth + 1);
            if (awaited == kNoId || awaited == store_.unknown()) {
                return awaited;
            }
            output.push_back(awaited);
        }
        return std::ranges::equal(inputs, output) ? value : store_.union_of(output);
    }
    if (shape.kind == TermKind::nominal && shape.name == builtins_.promise) {
        return shape.count == 1 ? javascript_awaited(store_.args(resolved)[0], depth + 1)
                                : store_.unknown();
    }
    const bool module = shape.kind == TermKind::nominal &&
                        store_.name(shape.name).starts_with(extract::kModuleType);
    if (builtins_.then != kNoId && !module) {
        const bool own = shape.kind == TermKind::nominal &&
                         member_owner(real(shape.name), builtins_.then, false) != kNoId;
        const bool maybe_thenable =
            own || (shape.kind == TermKind::nominal &&
                    std::ranges::any_of(searched_, [&](const auto& entry) {
                        const auto* type = find_class(entry.first);
                        return type == nullptr ||
                               (entry.second >= kMaxBaseDepth && !type->bases.empty());
                    }));
        if (maybe_thenable && !own && builtins_.wrappers) {
            // Another file says whether it has a `then` (Lookup::step).
            return foreign(resolved, store_.intern(extract::kAwaitStep));
        }
        const auto labels =
            shape.kind == TermKind::record ? store_.labels(resolved) : std::span<const Sym>{};
        const bool structural = std::ranges::find(labels, builtins_.then) != labels.end();
        if (maybe_thenable || structural) {
            // An await may call a structural thenable's callback. Without an
            // adopted result signature it cannot return the receiver's type.
            return store_.unknown();
        }
    }
    if (shape.kind != TermKind::nominal && elsewhere(resolved)) {
        // `Promise<..>` of what another file says. Awaited twice, it is what once gives.
        const auto step = store_.intern(extract::kAwaitStep);
        return shape.name == step ? value : foreign(resolved, step);
    }
    return shape.kind == TermKind::prim || shape.kind == TermKind::record ||
                   shape.kind == TermKind::table || shape.kind == TermKind::function ||
                   shape.kind == TermKind::nominal
               ? value
               : store_.unknown();
}

bool Solver::elsewhere(TermId value) const {
    const Term& t = store_.term(value);
    return builtins_.wrappers &&
           (t.kind == TermKind::external ||
            (t.kind == TermKind::foreign &&
             (builtins_.names_values || store_.name(t.name) != kClassItself)) ||
            (t.kind == TermKind::nominal && !is_class(real(t.name))));
}

bool Solver::hands_on(TermId value, const Constraint& c, std::uint32_t index) {
    if (const Term& t = store_.term(value);
        builtins_.channel != kNoId && t.kind == TermKind::nominal &&
        (t.name == builtins_.channel || t.name == builtins_.map || t.name == builtins_.array)) {
        // Of a channel what it gives, of a map what is at a key: the last argument. The one name
        // of a `range` over anything but a channel is an index or a key, of which nothing is told.
        const auto taken =
            t.name == builtins_.channel ? ConstraintKind::unwrap : ConstraintKind::element;
        if (c.kind == taken && t.count != 0) {
            unify(c.b, store_.args(value).back(), index);
        }
        return true;
    }
    // The plugin says what `Option` and its `?` are, and the resolver whether that `Option` is
    // the library's: a path, as a member of a type from another file is.
    if (elsewhere(value)) {
        unify(c.b, foreign(value, c.member), index);
    }
    return true;
}

bool Solver::decide_call(const Constraint& c, std::uint32_t index) {
    const auto callee = subject(c.a);
    const Term term = store_.term(callee);
    if (term.kind == TermKind::var || (builtins_.python_mro && null_like(callee))) {
        return false; // None: what it is given may still be found (beside_none)
    }
    const bool foreign_type =
        term.kind == TermKind::foreign && store_.name(term.name) == kClassItself;
    switch (c.kind) {
    case ConstraintKind::call:
        if (term.kind == TermKind::statics) {
            if (builtins_.python_mro) {
                if (is_self(term.name) || made_by_metaclass(term.name)) {
                    return true; // `cls()` makes what the class below is; a `__call__` decides
                }
                bool local = false;
                Sym owner = kNoId;
                const auto create =
                    find_member(term.name, store_.intern("__new__"), 0, local, owner);
                if (create != kNoId && owner == kNoId) { // a base of another file may have one
                    const auto klass = real(term.name);
                    unify(c.b, made_elsewhere(klass, foreign_class(klass)), index);
                    return true;
                }
                if (create != kNoId) {
                    const auto signature = store_.shallow(create);
                    const auto kind = store_.term(signature).kind;
                    if (kind == TermKind::var) {
                        return false;
                    }
                    return give(c, index,
                                kind == TermKind::function ? store_.args(signature).back()
                                                           : store_.unknown());
                }
            }
            unify(c.b, instance(term.name, {}), index);
        } else if (foreign_type && builtins_.names_values) { // `const own = make; own()`
            const auto made = store_.external(store_.term(store_.args(callee)[0]).name);
            store_.passed().gives(made, index);
            unify(c.b, made, index);
        } else if (foreign_type) {
            unify(c.b, made_elsewhere(store_.term(store_.args(callee)[0]).name, callee), index);
        } else if (term.kind == TermKind::foreign && !store_.name(term.name).ends_with(")")) {
            // `repo.find()`, Repo from another file: what `find` returns.
            const auto called = std::string(store_.name(term.name)) + "()";
            const auto made = store_.foreign(store_.intern(called), store_.args(callee)[0]);
            store_.passed().gives(made, index);
            unify(c.b, made, index);
        } else if (term.kind == TermKind::function) {
            const auto made = signatures_.find(index);
            const bool again = made != signatures_.end(); // its arguments flow already
            const auto signature = again ? made->second : instantiate_method(callee);
            if (signature == store_.unknown()) {
                return true;
            }
            const auto sig = store_.args(signature);
            const std::vector<TermId> params(sig.begin(), sig.end() - 1);
            const auto result = sig.back();
            for (std::uint32_t i = 0; !again && i < c.count && i < params.size(); ++i) {
                add({.kind = ConstraintKind::flows,
                     .a = call_args_[c.first + i],
                     .b = params[i],
                     .member = 0,
                     .first = 0,
                     .count = 0,
                     .why = c.why});
            }
            if (!give(c, index, result)) {
                signatures_.insert_or_assign(index, signature);
                return false;
            }
        }
        return true;
    case ConstraintKind::construct:
        if (foreign_type) {
            unify(c.b, made_elsewhere(store_.term(store_.args(callee)[0]).name, callee), index);
        } else if (term.kind == TermKind::statics) {
            const auto made_by = own_constructor(real(term.name));
            if (made_by.unknown) {
                return true; // unknown
            }
            if (made_by.elsewhere) {
                unify(c.b, made_elsewhere(real(term.name), foreign_class(real(term.name))), index);
                return true;
            }
            if (made_by.own == kNoId) {
                unify(c.b, instance(term.name, c), index);
                return true;
            }
            // `def self.new` gives whatever it returns.
            const auto made = store_.shallow(made_by.own);
            if (store_.term(made).kind == TermKind::var) {
                return false;
            }
            if (store_.term(made).kind == TermKind::function) {
                const auto result = store_.args(made).back();
                if (store_.term(store_.shallow(result)).kind == TermKind::var) {
                    return false;
                }
                unify(c.b, seen_from(index, result), index);
            }
        }
        return true;
    case ConstraintKind::await_: {
        if (builtins_.javascript_await) {
            if (elsewhere(callee) &&
                !(term.kind == TermKind::nominal && term.name == builtins_.promise)) {
                return hands_on(callee, c, index);
            }
            const auto value = javascript_awaited(store_.shallow(c.a), 0);
            if (value == kNoId) {
                return false;
            }
            if (value != store_.unknown()) {
                unify(c.b, store_.shallow(value), index); // a copy, as in give()
                doubts_.told[index] = value;
            }
        } else if (term.kind == TermKind::nominal && term.name == builtins_.promise &&
                   term.count == 1) {
            const auto held = store_.args(callee)[0];
            const auto given = builtins_.python_mro ? store_.shallow(held) : held; // give()
            unify(c.b, given, index);
            if (given != held) {
                doubts_.told[index] = held;
            }
        } else {
            return hands_on(callee, c, index);
        }
        return true;
    }
    case ConstraintKind::element:
        if (term.kind == TermKind::nominal && term.name == builtins_.array && term.count == 1) {
            unify(c.b, store_.args(callee)[0], index);
            return true;
        }
        return hands_on(callee, c, index);
    case ConstraintKind::unwrap:
        return hands_on(callee, c, index);
    case ConstraintKind::equal:
    case ConstraintKind::flows:
    case ConstraintKind::member_read:
    case ConstraintKind::member_write:
    case ConstraintKind::agree:
    case ConstraintKind::narrow:
        break;
    }
    return true;
}

} // namespace ulsp::analysis::types
