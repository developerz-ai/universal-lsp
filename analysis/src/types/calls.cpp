// Calls, `new`, `await`, indexing, and the values that must agree: decided
// once their subject has a shape (solver.hpp).
#include "analysis/extract/type_hints.hpp"
#include "analysis/types/solver.hpp"

#include <algorithm>

namespace ulsp::analysis::types {

TermId Solver::seen_from(std::uint32_t call, TermId result) {
    const Term self = store_.term(store_.shallow(result));
    if (self.kind == TermKind::union_) { // `?static`
        std::vector<TermId> members;
        for (const auto m : store_.args(store_.shallow(result))) {
            members.push_back(m);
        }
        bool changed = false;
        for (auto& m : members) {
            const auto seen = seen_from(call, m);
            changed = changed || seen != m;
            m = seen;
        }
        return changed ? store_.union_of(members) : result;
    }
    if (self.kind != TermKind::nominal || !is_self(self.name)) {
        return result;
    }
    const auto on = receivers_.find(call);
    if (on == receivers_.end()) {
        return result;
    }
    const Term receiver = store_.term(subject(on->second));
    if (receiver.kind == TermKind::statics) {
        return store_.nominal(receiver.name); // `def self.build = new`
    }
    return receiver.kind == TermKind::nominal ? subject(on->second) : store_.unknown();
}

bool Solver::decide_agree(const Constraint& c, std::uint32_t index) {
    const auto result = store_.shallow(c.b);
    TermId kept = kNoId;
    std::vector<TermId> nulls; // a path may give null: so may the value
    bool pending = false;
    for (std::uint32_t i = 0; i < c.count; ++i) {
        auto value = store_.shallow(call_args_[c.first + i]);
        if (value == result) {
            continue; // `x = x`
        }
        if (store_.term(value).kind == TermKind::union_) {
            const auto p = parts(value);
            nulls.insert(nulls.end(), p.null_like.begin(), p.null_like.end());
            if (!p.null_like.empty()) {
                value =
                    p.rest.empty() ? p.null_like.front() : store_.shallow(store_.union_of(p.rest));
            }
        }
        const Term& t = store_.term(value);
        if (t.kind == TermKind::var) {
            pending = true;
            continue;
        }
        if (null_like(value)) {
            nulls.push_back(value);
            continue;
        }
        if (never(value)) {
            continue; // a path that never ends here
        }
        if (value == store_.unknown() || (kept != kNoId && kept != value)) {
            unify(c.b, store_.unknown(), index);
            return true;
        }
        kept = value;
    }
    if (pending) {
        return false; // one never known leaves the result unknown
    }
    if (kept != kNoId) {
        nulls.push_back(kept);
    }
    if (!nulls.empty()) {
        unify(c.b, store_.union_of(nulls), index);
    }
    return true;
}

bool Solver::null_like(TermId t) const {
    return std::ranges::find(builtins_.nullish, t) != builtins_.nullish.end();
}

bool Solver::never(TermId t) const {
    const Term& term = store_.term(t);
    return term.kind == TermKind::prim && store_.name(term.name) == kNever;
}

bool Solver::null_like_or_never(TermId t) const {
    return null_like(t) || never(t);
}

std::vector<TermId> Solver::absent_part(const Parts& p) const {
    auto kept = p.null_like;
    for (const auto m : p.rest) {
        const Term& t = store_.term(m);
        const auto name = t.kind == TermKind::prim ? store_.name(t.name) : std::string_view{};
        const bool boolean = name == "bool" || name == "boolean" || name == "Boolean";
        if (boolean || t.kind == TermKind::external || t.kind == TermKind::foreign ||
            t.kind == TermKind::unknown) {
            kept.push_back(m); // may be false
        }
    }
    return kept;
}

bool Solver::may_be_falsy(const Parts& p) const {
    // A class or a function is true; a scalar, an array, what is not known, and
    // an object too: PHP's SimpleXMLElement is false when empty, and which
    // classes extend it is not read (the PHP rules name no base clause).
    return !p.null_like.empty() || std::ranges::any_of(p.rest, [&](TermId m) {
        const auto kind = store_.term(m).kind;
        return !never(m) && kind != TermKind::statics && kind != TermKind::function;
    });
}

Solver::Parts Solver::parts(TermId t) {
    Parts out;
    std::vector<TermId> pending{store_.shallow(t)};
    while (!pending.empty() && step()) {
        const auto m = pending.back();
        pending.pop_back();
        switch (store_.term(m).kind) {
        case TermKind::union_: // a member bound to a union since it was made
            for (const auto inner : store_.args(m)) {
                pending.push_back(store_.shallow(inner));
            }
            break;
        case TermKind::var:
            out.open = true;
            [[fallthrough]];
        default:
            (null_like(m) ? out.null_like : out.rest).push_back(m);
            break;
        }
    }
    return out;
}

bool Solver::decide_narrow(const Constraint& c, std::uint32_t index) {
    const auto from = store_.shallow(c.a);
    const auto p = parts(from);
    if (p.open) {
        return false;
    }
    const auto type_of = [this](std::span<const TermId> members) {
        return members.empty() ? store_.prim(kNever) : store_.union_of(members);
    };
    switch (static_cast<Narrow>(c.member)) {
    case Narrow::present:
        // Nothing to take away: the same value, with what explains it.
        unify(c.b, p.null_like.empty() ? c.a : type_of(p.rest), index);
        return true;
    case Narrow::absent:
        unify(c.b, type_of(absent_part(p)), index);
        return true;
    case Narrow::after_present:
    case Narrow::after_absent:
    case Narrow::after_falsy: {
        const auto narrow = static_cast<Narrow>(c.member);
        const bool runs = narrow == Narrow::after_present
                              ? std::ranges::any_of(p.rest, [&](TermId m) { return !never(m); })
                          : narrow == Narrow::after_absent ? !absent_part(p).empty()
                                                           : may_be_falsy(p);
        unify(c.b, runs ? call_args_[c.first] : store_.prim(kNever), index);
        return true;
    }
    case Narrow::built_in: {
        const bool built_in = std::ranges::all_of(
            p.rest, [&](TermId m) { return store_.term(m).kind == TermKind::prim; });
        unify(c.b, built_in ? call_args_[c.first] : store_.unknown(), index);
        return true;
    }
    case Narrow::through: {
        const auto value = store_.shallow(call_args_[c.first]);
        const auto kind = store_.term(value).kind;
        if (kind == TermKind::var) {
            return false;
        }
        // What another file says it is has no null to show: the name is kept.
        if ((p.null_like.empty() && !builtins_.safe_calls_nullable) || kind == TermKind::external ||
            kind == TermKind::foreign || kind == TermKind::unknown) {
            unify(c.b, call_args_[c.first], index);
            return true;
        }
        const std::vector<TermId> both{value, builtins_.nullish.front()};
        unify(c.b, store_.union_of(both), index);
        return true;
    }
    }
    return true;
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
                         member_owner(shape.name, builtins_.then, false) != kNoId;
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
            (t.kind == TermKind::foreign && store_.name(t.name) != kClassItself) ||
            (t.kind == TermKind::nominal && !is_class(real(t.name))));
}

bool Solver::hands_on(TermId value, const Constraint& c, std::uint32_t index) {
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
    if (term.kind == TermKind::var) {
        return false;
    }
    const bool foreign_type =
        term.kind == TermKind::foreign && store_.name(term.name) == kClassItself;
    switch (c.kind) {
    case ConstraintKind::call:
        if (term.kind == TermKind::statics) {
            if (builtins_.python_mro) {
                if (made_by_metaclass(term.name)) {
                    return true; // its `__call__` decides: unknown
                }
                bool local = false;
                Sym owner = kNoId;
                const auto create =
                    find_member(term.name, store_.intern("__new__"), 0, local, owner);
                if (create != kNoId) {
                    const auto signature = store_.shallow(create);
                    const auto kind = store_.term(signature).kind;
                    if (kind == TermKind::var) {
                        return false;
                    }
                    const auto result = kind == TermKind::function ? store_.args(signature).back()
                                                                   : store_.unknown();
                    unify(c.b, result, index);
                    return true;
                }
            }
            unify(c.b, instance(term.name, {}), index);
        } else if (foreign_type) {
            unify(c.b, made_elsewhere(store_.term(store_.args(callee)[0]).name, callee), index);
        } else if (term.kind == TermKind::foreign && !store_.name(term.name).ends_with(")")) {
            // `repo.find()`, Repo from another file: what `find` returns.
            const auto called = std::string(store_.name(term.name)) + "()";
            unify(c.b, store_.foreign(store_.intern(called), store_.args(callee)[0]), index);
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
            if (store_.term(store_.shallow(result)).kind == TermKind::var && !generic_reads_ &&
                receivers_.contains(index)) {
                signatures_.insert_or_assign(index, signature);
                return false; // it may be `self`: what it is decides what the call gives
            }
            unify(c.b, seen_from(index, result), index);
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
                unify(c.b, value, index);
            }
        } else if (term.kind == TermKind::nominal && term.name == builtins_.promise &&
                   term.count == 1) {
            unify(c.b, store_.args(callee)[0], index);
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
