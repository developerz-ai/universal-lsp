// The waiting constraints: member reads and writes (calls, `new`, `await` and
// indexing: calls.cpp). Each is decided once its subject has a shape, and never
// before: a read of a field no write has produced yet waits, so the result
// does not depend on whether the read or the write was generated first.
#include "analysis/extract/type_hints.hpp"
#include "analysis/types/solver.hpp"

#include <algorithm>

namespace ulsp::analysis::types {

TermId Solver::subject(TermId t) {
    t = store_.shallow(t);
    if (store_.term(t).kind != TermKind::union_) {
        return t;
    }
    TermId kept = kNoId;
    std::vector<TermId> inner; // members bound to a union since it was made
    for (auto from = t;;) {
        for (const auto m : store_.args(from)) {
            const auto s = store_.shallow(m);
            if (null_like(s)) {
                continue;
            }
            if (store_.term(s).kind == TermKind::union_) {
                inner.push_back(s);
                continue;
            }
            if (kept != kNoId) {
                return store_.unknown(); // a real union: no single receiver type
            }
            kept = s;
        }
        if (inner.empty() || !step()) {
            break;
        }
        from = inner.back();
        inner.pop_back();
    }
    return kept == kNoId || !inner.empty() ? store_.unknown() : kept;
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
    searched_class(klass, member);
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
        wakeup_.touched_terms.push_back(m->second);
        return m->second;
    }
    if (info.table != kNoId) {
        wakeup_.touched_terms.push_back(info.table); // a table not known yet may come
        const auto table = store_.shallow(info.table);
        if (store_.term(table).kind == TermKind::table) {
            searched_table(store_.term(table).name, member);
            const auto& fields = tables_[store_.term(table).name];
            if (const auto f = fields.find(member); f != fields.end()) {
                wakeup_.touched_terms.push_back(f->second);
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
    const bool alternative = !otherwise_.empty() && otherwise_.contains(index);
    if (!final_ && !extended_.empty() && extended_.contains(c.member)) {
        return false; // an extension not read yet may be the one
    }
    switch (term.kind) {
    case TermKind::var:
        return false;
    case TermKind::record: {
        if (doubts_.open_members) {
            doubts_.entries.push_back(index);
        }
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
            searched_table(term.name, c.member);
            return false; // a later write may add it
        }
        unify(c.b, f->second, index);
        return true;
    }
    case TermKind::nominal: {
        if (store_.name(c.member).ends_with(')')) { // `run(0)`: what its `run` takes
            return read_parameter(obj, c, index);
        }
        bool local = false;
        Sym owner = kNoId;
        const auto klass = real(term.name);
        wakeup_.touched_classes.push_back(term.name); // a self type may name another class
        const auto found = find_member(klass, c.member, 0, local, owner);
        // `this.me()`, where a base in another file has `me`: it stays the object's (seen_on).
        const auto whole = builtins_.own_self && is_self(term.name) ? obj : store_.nominal(klass);
        if (found != kNoId && owner == kNoId) { // Python: a base of another file comes first
            if (!final_) {
                return false; // this file may still give the class one of its own
            }
            read_elsewhere(whole, c, index);
            return true;
        }
        if (found == kNoId && !local) { // a type from another file: the resolver finds it
            read_elsewhere(obj, c, index);
            return true;
        }
        if (found == kNoId) {
            const bool base_elsewhere = builtins_.open_bases && !searched_whole();
            if (!final_ || !(builtins_.open_classes || alternative || base_elsewhere)) {
                return false; // a class of this file may still gain the member
            }
            if (!searched_whole()) { // a base's of another file comes first
                read_elsewhere(whole, c, index);
            } else if (const auto extension = seen_extension(c); extension != kNoId) {
                unify(c.b, extension, index);
            } else {
                read_missing(store_.nominal(klass), c, index);
            }
            return true;
        }
        if (classes_[owner].several.contains(c.member)) {
            read_elsewhere(whole, c, index);
            return true;
        }
        if ((!extensions_.empty() || !local_extensions_.empty()) && seen_extension(c) != kNoId) {
            return true; // the arguments decide between the two
        }
        if (alternative && builtins_.overloads && otherwise_.find(index)->second.called) {
            return true; // its own `apply`, or the standard one: the arguments decide
        }
        // `new B().far`, a getter of the class above that gives `this.near`: whose, once it is
        // known. For `this` in its own class it is the same.
        if (builtins_.own_self && !builtins_.python_mro) {
            if (is_self(term.name) && klass == owner) {
                if (below(obj)) {
                    own_members_.insert(c.b);
                }
            } else if ((!generic_reads_ && open(found)) || late_self(obj, found, index)) {
                return false;
            }
        }
        if (!classes_[owner].params.empty()) {
            return read_generic(obj, owner, found, c, index);
        }
        const auto seen = builtins_.own_self ? seen_on(obj, found) : found;
        unify(c.b, seen, index);
        if (seen != found) {
            doubts_.told[index] = found;
        }
        return true;
    }
    case TermKind::statics: {
        const auto klass = real(term.name);
        wakeup_.touched_classes.push_back(term.name); // a self type may name another class
        searched_class(klass, c.member);
        if (const auto* info = find_class(klass)) {
            if (const auto s = info->statics.find(c.member); s != info->statics.end()) {
                const bool several = info->several.contains(c.member);
                unify(c.b, several ? foreign(foreign_class(klass), c.member) : s->second, index);
                return true;
            }
        }
        if (builtins_.python_mro) {
            return read_class_attribute(klass, c, index);
        }
        if (builtins_.open_classes) {
            if (!final_) {
                return false;
            }
            if (alternative) {
                read_missing(obj, c, index);
            } else {
                unify(c.b, foreign(foreign_class(klass), c.member), index);
            }
        }
        return true;
    }
    case TermKind::external:
    case TermKind::foreign:
        read_elsewhere(obj, c, index);
        return true;
    case TermKind::prim:
        if (builtins_.python_mro && null_like(obj)) {
            return false; // `self.api = None`: what it is given may still be found (beside_none)
        }
        [[fallthrough]];
    case TermKind::function:
        if (alternative) {
            read_missing(obj, c, index);
        }
        return true;
    case TermKind::unknown:
    case TermKind::union_:
        return true;
    }
    return true;
}

TermId Solver::foreign_class(Sym name) {
    return store_.foreign(store_.intern(kClassItself), store_.nominal(name));
}

TermId Solver::foreign(TermId receiver, Sym member) {
    if (const auto step = store_.name(member); extract::calls_with(step)) {
        const Term held = store_.term(receiver);
        const auto name = held.kind == TermKind::foreign ? store_.name(held.name) : step;
        if (name != kClassItself && name.find_first_of("'()~") == std::string_view::npos) {
            // `Deps run '(0)`: what `run` holds may have no name, and `run(0)` says it all.
            const auto taken = std::string(name) + std::string(step.substr(1));
            return foreign(store_.args(receiver)[0], store_.intern(taken));
        }
    }
    // A path longer than this is unknown: each hop is a lookup in the resolver, all but the
    // one that says the base is the class itself. What a library type hands on by syntax
    // (`'await`, `'?`) is read off its name: more of those fit.
    constexpr int kMaxHops = 6;
    constexpr int kMaxSteps = 12;
    int hops = 0;
    int steps = 0;
    const auto count = [&](Sym step) {
        const auto name = store_.name(step);
        ++steps;
        hops += name == kClassItself || name.starts_with(extract::kSyntaxStep) ? 0 : 1;
        return hops <= kMaxHops && steps <= kMaxSteps;
    };
    bool fits = count(member);
    for (auto r = receiver; fits && store_.term(r).kind == TermKind::foreign;
         r = store_.args(r)[0]) {
        fits = count(store_.term(r).name);
    }
    if (!fits) {
        return store_.unknown();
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

bool Solver::read_parameter(TermId obj, const Constraint& c, std::uint32_t index) {
    // `x.run = (at) => ..`, with a `run(at: Place)` in this file: a path would be another type
    // beside the one that the assignment gives `at`. What has no type here, `(row: Row) => void`
    // or one of two, and all of `...rows: Row[]` the resolver reads as they are written.
    const auto [method, place, _] = extract::taken(store_.name(c.member));
    const auto name = method.empty() ? kNoId : store_.intern(std::string(method));
    bool local = false;
    Sym owner = kNoId;
    const auto found =
        name == kNoId ? kNoId : find_member(real(store_.term(obj).name), name, 0, local, owner);
    if (found != kNoId && owner != kNoId && classes_[owner].params.empty() &&
        !classes_[owner].uncounted.contains(name)) {
        const Term function = store_.term(store_.shallow(found));
        if (function.kind == TermKind::var && !final_) {
            return false;
        }
        if (function.kind == TermKind::function && function.name == 0 &&
            place + 1 < function.count) {
            const auto type = store_.shallow(store_.args(store_.shallow(found))[place]);
            const auto one = parts(type).rest; // but for what is null
            const auto kind = one.size() == 1 ? store_.term(one.front()).kind : TermKind::unknown;
            if (kind != TermKind::function && kind != TermKind::unknown &&
                store_.term(type).kind != TermKind::var) {
                unify(c.b, seen_on(obj, type), index);
                return true;
            }
        }
    }
    read_elsewhere(obj, c, index);
    return true;
}

bool Solver::read_generic(TermId obj, Sym owner, TermId found, const Constraint& c,
                          std::uint32_t index) {
    const auto& params = classes_[owner].params;
    const auto args = store_.args(obj);
    const auto klass = real(store_.term(obj).name);
    const bool own = klass == owner;
    // The copy, or whose it is, says nothing of what the member rests on.
    const auto copied = [&](TermId copy) {
        unify(c.b, builtins_.own_self ? seen_on(obj, copy) : copy, index);
        doubts_.told[index] = found;
        return true;
    };
    if (own && std::ranges::equal(args, params)) {
        return copied(found); // `this.value` inside `Box<T>`: T itself
    }
    if (!generic_reads_) {
        return false; // the member's type is copied once it is complete
    }
    // Each parameter replaced by the use's argument, through the bases when
    // the member is inherited (`Shelf<number>` reads Box<number[]>'s).
    std::vector<TermId> seen;
    if (!owner_args(klass, args, owner, 0, seen)) {
        seen.clear();
    }
    auto replace = substitution(owner, seen);
    if (const auto f = store_.shallow(found);
        store_.term(f).kind == TermKind::var && !replace.contains(store_.term(f).name)) {
        return true; // a member nothing typed: unknown, never a shared variable
    }
    return copied(instantiate_at(found, replace, 0));
}

bool Solver::write_member(const Constraint& c, std::uint32_t index) {
    const auto obj = subject(c.a);
    const Term term = store_.term(obj);
    const auto written = [&](TermId to) {
        doubts_.told[index] = to;
        if (doubts_.dynamic) {
            doubts_.written.insert(store_.term(to).name);
        }
        doubts_.open_member(to, term.kind == TermKind::table ? kNoId : real(term.name), c.member);
        if (c.first != 0) {
            declare_member(to); // Python `self.count: int = 0`
        }
    };
    // Member slots outlive any one function: level 0, never generalized.
    // A declared member (a TS field) takes values that flow into it; a Lua
    // class's instance field has one type, or none.
    auto slot = [&](FlatMap<Sym, TermId>& slots, bool declared) {
        if (const auto s = slots.find(c.member); s != slots.end()) {
            written(s->second);
            const bool typed =
                !doubts_.dynamic || doubts_.declared.contains(store_.term(s->second).name);
            const bool none =
                builtins_.python_mro && !typed && null_like(store_.shallow(s->second));
            if (declared && !none) {
                flows(c.b, s->second, index, typed);
                doubts_.told[index] = s->second; // not a copy of it
            } else {
                unify(s->second, c.b, index);
            }
            return;
        }
        const auto fresh = store_.fresh_var(0);
        slots.emplace(c.member, fresh);
        member_added(real(term.name), c.member);
        written(fresh);
        unify(fresh, c.b, index);
    };
    switch (term.kind) {
    case TermKind::var:
        return false;
    case TermKind::table: {
        auto& fields = tables_[term.name];
        if (const auto f = fields.find(c.member); f != fields.end()) {
            written(f->second);
            unify(f->second, c.b, index); // a Lua field has one type, or none
            return true;
        }
        const auto fresh = store_.fresh_var(0);
        written(fresh);
        tables_[term.name].emplace(c.member, fresh);
        field_added(term.name, c.member);
        unify(fresh, c.b, index);
        return true;
    }
    case TermKind::nominal:
        if (const auto it = classes_.find(real(term.name)); it != classes_.end()) {
            // A write through `Box<string>` must not decide what T is for
            // every Box: only the class's own `this` writes its slots.
            const bool own = std::ranges::equal(store_.args(obj), it->second.params);
            if (it->second.params.empty() || own) {
                const auto adds = adds_member(it->first, c.member, false);
                if (!adds) {
                    return false;
                }
                if (*adds) {
                    if (builtins_.python_mro && !it->second.members.contains(c.member)) {
                        it->second.of_objects.insert(c.member);
                    }
                    slot(it->second.members, it->second.table == kNoId);
                }
            }
        }
        return true;
    case TermKind::statics:
        if (const auto it = classes_.find(real(term.name)); it != classes_.end()) {
            const auto adds = adds_member(it->first, c.member, true);
            if (!adds) {
                return false;
            }
            if (*adds) { // `cls.far = Store()`: an instance has it too, in Python
                it->second.of_objects.erase(c.member);
                slot(builtins_.python_mro ? it->second.members : it->second.statics,
                     it->second.table == kNoId);
            }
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

} // namespace ulsp::analysis::types
