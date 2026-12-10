// The waiting constraints: member reads and writes, calls, `new`, `await`
// and indexing. Each is decided once its subject has a shape, and never
// before: a read of a field no write has produced yet waits, so the result
// does not depend on whether the read or the write was generated first.
#include "analysis/types/solver.hpp"

#include <algorithm>

namespace ulsp::analysis::types {

TermId Solver::subject(TermId t) {
    t = store_.shallow(t);
    if (store_.term(t).kind != TermKind::union_) {
        return t;
    }
    TermId kept = kNoId;
    for (const auto m : store_.args(t)) {
        const auto s = store_.shallow(m);
        if (std::ranges::find(builtins_.nullish, s) != builtins_.nullish.end()) {
            continue;
        }
        if (kept != kNoId) {
            return store_.unknown(); // a real union: no single receiver type
        }
        kept = s;
    }
    return kept == kNoId ? store_.unknown() : kept;
}

Sym Solver::member_owner(Sym klass, Sym member, bool statics) {
    if (statics) {
        const auto* info = find_class(klass);
        return info != nullptr && info->statics.contains(member) ? klass : kNoId;
    }
    bool local = false;
    Sym owner = kNoId;
    return find_member(klass, member, 0, local, owner) == kNoId ? kNoId : owner;
}

TermId Solver::find_member(Sym klass, Sym member, int depth, bool& local, Sym& owner) {
    if (depth == 0) {
        searched_.clear();
    }
    // Revisit a shared base only when a shorter path can reach more ancestors.
    const auto seen = searched_.find(klass);
    if ((seen != searched_.end() && seen->second <= depth) || !step()) {
        return kNoId;
    }
    searched_.insert_or_assign(klass, depth);
    const auto it = classes_.find(klass);
    if (it == classes_.end()) {
        if (builtins_.python_mro && depth > 0) {
            owner = kNoId;
            return store_.unknown(); // a base outside this file may define the member
        }
        return kNoId;
    }
    local = true;
    owner = klass;
    const ClassInfo& info = it->second;
    if (const auto m = info.members.find(member); m != info.members.end()) {
        return m->second;
    }
    if (info.table != kNoId) {
        const auto table = store_.shallow(info.table);
        if (store_.term(table).kind == TermKind::table) {
            const auto& fields = tables_[store_.term(table).name];
            if (const auto f = fields.find(member); f != fields.end()) {
                return f->second;
            }
        }
    }
    if (depth >= kMaxBaseDepth) {
        return kNoId; // a deeper (or cyclic) hierarchy is unknown, never a hang
    }
    const std::vector<Sym> bases = info.bases;
    for (const auto base : bases) {
        bool ignored = false;
        if (const auto found = find_member(base, member, depth + 1, ignored, owner);
            found != kNoId) {
            // Depth-first search cannot prove Python's C3 order through a diamond.
            if (owner == kNoId || (builtins_.python_mro && bases.size() > 1 && owner != base)) {
                owner = kNoId;
                return store_.unknown();
            }
            return found;
        }
    }
    return kNoId;
}

bool Solver::read_member(const Constraint& c, std::uint32_t index) {
    const auto obj = subject(c.a);
    const Term term = store_.term(obj);
    switch (term.kind) {
    case TermKind::var:
        return false;
    case TermKind::record: {
        const auto labels = store_.labels(obj);
        for (std::size_t i = 0; i < labels.size(); ++i) {
            if (labels[i] == c.member) {
                unify(c.b, store_.args(obj)[i], index);
            }
        }
        return true; // absent from a closed record: unknown
    }
    case TermKind::table: {
        const auto& fields = tables_[term.name];
        const auto f = fields.find(c.member);
        if (f == fields.end()) {
            return false; // a later write may add it
        }
        unify(c.b, f->second, index);
        return true;
    }
    case TermKind::nominal: {
        bool local = false;
        Sym owner = kNoId;
        const auto found = find_member(term.name, c.member, 0, local, owner);
        if (found != kNoId && owner == kNoId) {
            unify(c.b, found, index);
            return true;
        }
        if (found == kNoId && !local) {
            // A type from another file: its member is the resolver's to find.
            unify(c.b, foreign(obj, c.member), index);
            return true;
        }
        if (found == kNoId) {
            return false; // a class of this file may still gain the member
        }
        if (!classes_[owner].params.empty()) {
            return read_generic(obj, owner, found, c, index);
        }
        unify(c.b, found, index);
        return true;
    }
    case TermKind::statics: {
        if (const auto* info = find_class(term.name)) {
            if (const auto s = info->statics.find(c.member); s != info->statics.end()) {
                unify(c.b, s->second, index);
            }
        }
        return true;
    }
    case TermKind::external:
    case TermKind::foreign:
        unify(c.b, foreign(obj, c.member), index);
        return true;
    case TermKind::unknown:
    case TermKind::prim:
    case TermKind::function:
    case TermKind::union_:
        return true;
    }
    return true;
}

TermId Solver::foreign(TermId receiver, Sym member) {
    // A path longer than this is unknown: each hop is a lookup in the resolver.
    constexpr int kMaxHops = 4;
    int hops = 1;
    for (auto r = receiver; store_.term(r).kind == TermKind::foreign; r = store_.args(r)[0]) {
        if (++hops > kMaxHops) {
            return store_.unknown();
        }
    }
    return store_.foreign(member, receiver);
}

FlatMap<VarId, TermId> Solver::substitution(Sym klass, std::span<const TermId> args) {
    // A parameter the use gives no argument for (a raw `Box`) is a fresh
    // variable: unknown, never the class's own, shared by every use.
    FlatMap<VarId, TermId> out;
    const auto& params = classes_[klass].params;
    for (std::size_t i = 0; i < params.size(); ++i) {
        if (const auto p = store_.shallow(params[i]); store_.term(p).kind == TermKind::var) {
            out.insert_or_assign(store_.term(p).name,
                                 args.size() == params.size() ? args[i] : store_.fresh_var(level_));
        }
    }
    return out;
}

bool Solver::owner_args(Sym klass, std::span<const TermId> args, Sym owner, int depth,
                        std::vector<TermId>& out) {
    if (klass == owner) {
        out.assign(args.begin(), args.end());
        return true;
    }
    const auto* info = find_class(klass);
    if (info == nullptr || depth >= kMaxBaseDepth || !step()) {
        return false;
    }
    auto replace = substitution(klass, args);
    const auto bases = info->bases;
    const auto applied = info->base_types;
    for (std::size_t k = 0; k < bases.size(); ++k) {
        // `interface Child extends Holder<boolean>`: Holder's arguments, as
        // this use of Child sees them.
        std::vector<TermId> base_args;
        if (k < applied.size() && applied[k] != kNoId) {
            const auto t = instantiate_at(applied[k], replace, 0);
            const auto a = store_.args(t);
            base_args.assign(a.begin(), a.end());
        }
        if (owner_args(bases[k], base_args, owner, depth + 1, out)) {
            return true;
        }
    }
    return false;
}

bool Solver::read_generic(TermId obj, Sym owner, TermId found, const Constraint& c,
                          std::uint32_t index) {
    const auto& params = classes_[owner].params;
    const auto args = store_.args(obj);
    const bool own = store_.term(obj).name == owner;
    if (own && std::ranges::equal(args, params)) {
        unify(c.b, found, index); // `this.value` inside `Box<T>`: T itself
        return true;
    }
    if (!generic_reads_) {
        return false; // the member's type is copied once it is complete
    }
    // Each parameter replaced by the use's argument, through the bases when
    // the member is inherited (`Shelf<number>` reads Box<number[]>'s).
    std::vector<TermId> seen;
    if (!owner_args(store_.term(obj).name, args, owner, 0, seen)) {
        seen.clear();
    }
    auto replace = substitution(owner, seen);
    if (const auto f = store_.shallow(found);
        store_.term(f).kind == TermKind::var && !replace.contains(store_.term(f).name)) {
        return true; // a member nothing typed: unknown, never a shared variable
    }
    unify(c.b, instantiate_at(found, replace, 0), index);
    return true;
}

bool Solver::write_member(const Constraint& c, std::uint32_t index) {
    const auto obj = subject(c.a);
    const Term term = store_.term(obj);
    // Member slots outlive any one function: level 0, never generalized.
    // A declared member (a TS field) takes values that flow into it; a Lua
    // class's instance field has one type, or none.
    auto slot = [&](FlatMap<Sym, TermId>& slots, bool declared) {
        if (const auto s = slots.find(c.member); s != slots.end()) {
            if (declared) {
                flows(c.b, s->second, index);
            } else {
                unify(s->second, c.b, index);
            }
            return;
        }
        const auto fresh = store_.fresh_var(0);
        slots.emplace(c.member, fresh);
        unify(fresh, c.b, index);
    };
    switch (term.kind) {
    case TermKind::var:
        return false;
    case TermKind::table: {
        auto& fields = tables_[term.name];
        if (const auto f = fields.find(c.member); f != fields.end()) {
            unify(f->second, c.b, index); // a Lua field has one type, or none
            return true;
        }
        const auto fresh = store_.fresh_var(0);
        tables_[term.name].emplace(c.member, fresh);
        unify(fresh, c.b, index);
        return true;
    }
    case TermKind::nominal:
        if (const auto it = classes_.find(term.name); it != classes_.end()) {
            // A write through `Box<string>` must not decide what T is for
            // every Box: only the class's own `this` writes its slots.
            const bool own = std::ranges::equal(store_.args(obj), it->second.params);
            if (it->second.params.empty() || own) {
                slot(it->second.members, it->second.table == kNoId);
            }
        }
        return true;
    case TermKind::statics:
        if (const auto it = classes_.find(term.name); it != classes_.end()) {
            slot(it->second.statics, it->second.table == kNoId);
        }
        return true;
    case TermKind::unknown:
    case TermKind::prim:
    case TermKind::function:
    case TermKind::record:
    case TermKind::union_:
    case TermKind::external:
    case TermKind::foreign:
        return true;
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
        } else if (term.kind == TermKind::foreign && !store_.name(term.name).ends_with(")")) {
            // `repo.find()`, Repo from another file: what `find` returns.
            const auto called = std::string(store_.name(term.name)) + "()";
            unify(c.b, store_.foreign(store_.intern(called), store_.args(callee)[0]), index);
        } else if (term.kind == TermKind::function) {
            const auto signature = instantiate_method(callee);
            if (signature == store_.unknown()) {
                return true;
            }
            const auto sig = store_.args(signature);
            const std::vector<TermId> params(sig.begin(), sig.end() - 1);
            const auto result = sig.back();
            for (std::uint32_t i = 0; i < c.count && i < params.size(); ++i) {
                add({.kind = ConstraintKind::flows,
                     .a = call_args_[c.first + i],
                     .b = params[i],
                     .member = 0,
                     .first = 0,
                     .count = 0,
                     .why = c.why});
            }
            unify(c.b, result, index);
        }
        return true;
    case ConstraintKind::construct:
        if (term.kind == TermKind::statics) {
            unify(c.b, instance(term.name, c), index);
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
        break;
    }
    return true;
}

} // namespace ulsp::analysis::types
