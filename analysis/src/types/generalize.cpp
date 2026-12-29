// Let-generalization (levels, schemes, instantiation), and reading results
// back: zonk (deep resolution, depth-capped) and explain (the provenance
// chain of a variable, which survives path compression through `origin`).
#include "analysis/types/solver.hpp"

#include <algorithm>

namespace ulsp::analysis::types {
namespace {

constexpr int kMaxDepth = 64;

} // namespace

Scheme Solver::generalize(TermId type) {
    solve();
    Scheme s{.body = type, .quantified = {}};
    if (exhausted_) {
        return s;
    }
    lower_waiting_levels();
    stack_.clear();
    seen_.clear();
    stack_.push_back(type);
    while (!stack_.empty() && step()) {
        const auto cur = store_.shallow(stack_.back());
        stack_.pop_back();
        if (!seen_.insert(cur).second) {
            continue;
        }
        const Term& term = store_.term(cur);
        if (term.kind == TermKind::var) {
            if (store_.var(term.name).level > level_) {
                s.quantified.push_back(term.name);
            }
            continue;
        }
        for (const auto a : store_.args(cur)) {
            stack_.push_back(a);
        }
    }
    std::ranges::sort(s.quantified);
    return s;
}

TermId Solver::instantiate_at(TermId t, FlatMap<VarId, TermId>& fresh, int depth) {
    if (!step() || depth > kMaxDepth) {
        return store_.unknown();
    }
    t = store_.shallow(t);
    const Term term = store_.term(t);
    switch (term.kind) {
    case TermKind::var: {
        const auto it = fresh.find(term.name);
        return it == fresh.end() ? t : it->second;
    }
    case TermKind::nominal:
    case TermKind::function:
    case TermKind::record:
    case TermKind::union_:
    case TermKind::foreign: {
        const auto old = store_.args(t);
        std::vector<TermId> args(old.begin(), old.end());
        for (auto& a : args) {
            a = instantiate_at(a, fresh, depth + 1);
        }
        if (term.kind == TermKind::nominal) {
            return store_.nominal(term.name, args);
        }
        if (term.kind == TermKind::foreign) {
            return store_.foreign(term.name, args.front());
        }
        if (term.kind == TermKind::function) {
            const auto result = args.back();
            args.pop_back();
            return store_.function(args, result, term.name);
        }
        if (term.kind == TermKind::record) {
            const auto labels = store_.labels(t);
            const std::vector<Sym> ls(labels.begin(), labels.end());
            return store_.record(ls, args);
        }
        return store_.union_of(args);
    }
    case TermKind::unknown:
    case TermKind::prim:
    case TermKind::statics:
    case TermKind::table:
    case TermKind::external:
        return t;
    }
    return t;
}

TermId Solver::instantiate(const Scheme& scheme) {
    if (scheme.quantified.empty()) {
        return scheme.body;
    }
    FlatMap<VarId, TermId> fresh;
    for (const auto q : scheme.quantified) {
        fresh.emplace(q, store_.fresh_var(level_));
    }
    const auto made = instantiate_at(scheme.body, fresh, 0);
    doubts_.generalized.emplace(made, scheme.body);
    return made;
}

TermId Solver::method(std::span<const TermId> params, TermId result,
                      std::span<const TermId> type_params) {
    std::vector<VarId> vars;
    for (const auto p : type_params) {
        if (const auto& term = store_.term(p); term.kind == TermKind::var) {
            vars.push_back(term.name);
        }
    }
    if (vars.empty()) {
        return store_.function(params, result);
    }
    method_params_.push_back(std::move(vars));
    return store_.function(params, result, static_cast<std::uint32_t>(method_params_.size()));
}

TermId Solver::instantiate_method(TermId callee) {
    const auto scheme = store_.term(callee).name;
    if (scheme == 0) {
        return callee;
    }
    FlatMap<VarId, TermId> fresh;
    for (const auto var : method_params_[scheme - 1]) {
        const auto root = store_.find(var);
        if (!fresh.contains(root)) {
            fresh.emplace(root, store_.fresh_var(level_));
        }
    }
    return instantiate_at(callee, fresh, 0);
}

TermId Solver::zonk_at(TermId t, int depth) {
    if (exhausted_ || depth > kMaxDepth) {
        return store_.unknown();
    }
    const bool guessed = doubtful(t);
    t = store_.shallow(t);
    if (guessed && store_.term(t).kind != TermKind::prim) {
        return store_.unknown();
    }
    if (const auto it = zonked_.find(t); it != zonked_.end()) {
        return it->second;
    }
    TermId out = t;
    const Term term = store_.term(t);
    switch (term.kind) {
    case TermKind::nominal:
    case TermKind::function:
    case TermKind::record:
    case TermKind::union_:
    case TermKind::foreign: {
        const auto old = store_.args(t);
        std::vector<TermId> args(old.begin(), old.end());
        for (auto& a : args) {
            a = zonk_at(a, depth + 1);
        }
        if (term.kind == TermKind::nominal) {
            out = store_.nominal(term.name, args);
        } else if (term.kind == TermKind::foreign) {
            out = store_.foreign(term.name, args.front());
        } else if (term.kind == TermKind::function) {
            const auto result = args.back();
            args.pop_back();
            out = store_.function(args, result);
        } else if (term.kind == TermKind::record) {
            const auto labels = store_.labels(t);
            const std::vector<Sym> ls(labels.begin(), labels.end());
            out = store_.record(ls, args);
        } else {
            out = store_.union_of(args);
        }
        break;
    }
    case TermKind::unknown:
    case TermKind::var:
    case TermKind::prim:
    case TermKind::statics:
    case TermKind::table:
    case TermKind::external:
        break;
    }
    zonked_[t] = out;
    return out;
}

TermId Solver::zonk(TermId t) {
    return zonk_at(t, 0);
}

std::vector<std::uint32_t> Solver::explain(TermId t, std::size_t limit) const {
    std::vector<std::uint32_t> out;
    if (store_.term(t).kind != TermKind::var) {
        return out;
    }
    VarId v = store_.term(t).name;
    for (std::size_t guard = 0; out.size() < limit && guard < 4 * limit; ++guard) {
        const auto& node = store_.var(v);
        if (node.reason != kNoId && (out.empty() || out.back() != node.reason)) {
            out.push_back(node.reason);
        }
        if (node.parent != v) {
            v = node.origin;
            continue;
        }
        const auto from = copy_of(node.reason);
        if (from == kNoId || store_.find_const(from) == v) {
            break;
        }
        v = from;
    }
    return out;
}

VarId Solver::copy_of(std::uint32_t reason) const {
    if (!builtins_.python_mro || reason == kNoId) {
        return kNoId;
    }
    const auto& c = log_[reason];
    const auto from = c.kind == ConstraintKind::flows ? c.a : doubts_.told[reason];
    return from != kNoId && store_.term(from).kind == TermKind::var ? store_.term(from).name
                                                                    : kNoId;
}

} // namespace ulsp::analysis::types
