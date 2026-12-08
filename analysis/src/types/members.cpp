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

TermId Solver::find_member(Sym klass, Sym member, int depth, bool& local) {
    const auto it = classes_.find(klass);
    if (it == classes_.end()) {
        return kNoId;
    }
    local = true;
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
        if (const auto found = find_member(base, member, depth + 1, ignored); found != kNoId) {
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
        const auto found = find_member(term.name, c.member, 0, local);
        if (found != kNoId) {
            unify(c.b, found, index);
            return true;
        }
        return !local; // a class of this file may still gain the member
    }
    case TermKind::statics: {
        if (const auto* info = find_class(term.name)) {
            if (const auto s = info->statics.find(c.member); s != info->statics.end()) {
                unify(c.b, s->second, index);
            }
        }
        return true;
    }
    case TermKind::unknown:
    case TermKind::prim:
    case TermKind::function:
    case TermKind::union_:
    case TermKind::external:
        return true;
    }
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
            slot(it->second.members, it->second.table == kNoId);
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
        return true;
    }
    return true;
}

bool Solver::decide_call(const Constraint& c, std::uint32_t index) {
    const auto callee = subject(c.a);
    const Term term = store_.term(callee);
    if (term.kind == TermKind::var) {
        return false;
    }
    switch (c.kind) {
    case ConstraintKind::call:
        if (term.kind == TermKind::function) {
            const auto sig = store_.args(callee);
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
            unify(c.b, store_.nominal(term.name), index);
        }
        return true;
    case ConstraintKind::await_:
        if (term.kind == TermKind::nominal && term.name == builtins_.promise && term.count == 1) {
            unify(c.b, store_.args(callee)[0], index);
        } else if (term.kind == TermKind::prim || term.kind == TermKind::record ||
                   term.kind == TermKind::table || term.kind == TermKind::function ||
                   (term.kind == TermKind::nominal && term.name != builtins_.promise)) {
            unify(c.b, callee, index); // awaiting a non-promise is the value itself
        }
        return true;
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
