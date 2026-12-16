// Calls, `new`, `await`, indexing, and the values that must agree: decided
// once their subject has a shape (solver.hpp).
#include "analysis/types/solver.hpp"

#include <algorithm>

namespace ulsp::analysis::types {

TermId Solver::seen_from(std::uint32_t call, TermId result) {
    const Term self = store_.term(store_.shallow(result));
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
    bool pending = false;
    for (std::uint32_t i = 0; i < c.count; ++i) {
        const auto value = store_.shallow(call_args_[c.first + i]);
        const Term& t = store_.term(value);
        if (value == result) {
            continue; // `x = x`
        }
        if (t.kind == TermKind::var) {
            pending = true;
            continue;
        }
        if (std::ranges::find(builtins_.nullish, value) != builtins_.nullish.end() ||
            (t.kind == TermKind::prim && store_.name(t.name) == kNever)) {
            continue;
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
        unify(c.b, kept, index);
    }
    return true;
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
    if (builtins_.then != kNoId) {
        const bool maybe_thenable =
            shape.kind == TermKind::nominal &&
            (member_owner(shape.name, builtins_.then, false) != kNoId ||
             std::ranges::any_of(searched_, [&](const auto& entry) {
                 const auto* type = find_class(entry.first);
                 return type == nullptr || (entry.second >= kMaxBaseDepth && !type->bases.empty());
             }));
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
            unify(c.b, store_.args(callee)[0], index);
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
            unify(c.b, store_.args(callee)[0], index);
        } else if (term.kind == TermKind::statics) {
            // `def self.new` gives whatever it returns.
            if (const auto* info = find_class(real(term.name));
                info == nullptr || !info->statics.contains(builtins_.constructor)) {
                unify(c.b, instance(term.name, c), index);
            }
        }
        return true;
    case ConstraintKind::await_: {
        if (builtins_.javascript_await) {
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
        }
        return true;
    }
    case ConstraintKind::element:
        if (term.kind == TermKind::nominal && term.name == builtins_.array && term.count == 1) {
            unify(c.b, store_.args(callee)[0], index);
        }
        return true;
    case ConstraintKind::equal:
    case ConstraintKind::flows:
    case ConstraintKind::member_read:
    case ConstraintKind::member_write:
    case ConstraintKind::agree:
        break;
    }
    return true;
}

} // namespace ulsp::analysis::types
