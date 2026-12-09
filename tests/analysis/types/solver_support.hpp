// Shared helpers for the solver suites: hand-built constraints, rendering
// solved types, and comparing renderings across constraint orders.
#ifndef ULSP_TESTS_ANALYSIS_TYPES_SOLVER_SUPPORT_HPP
#define ULSP_TESTS_ANALYSIS_TYPES_SOLVER_SUPPORT_HPP

#include "analysis/types/solver.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::types::test {

inline Provenance here(std::string_view rule = "test") {
    return {.span = {}, .line = 0, .column = 0, .rule = rule};
}

inline Constraint eq(TermId a, TermId b) {
    return {.kind = ConstraintKind::equal,
            .a = a,
            .b = b,
            .member = 0,
            .first = 0,
            .count = 0,
            .why = here()};
}

inline Constraint flow(TermId a, TermId b) {
    auto c = eq(a, b);
    c.kind = ConstraintKind::flows;
    return c;
}

// Unbound variables render as `?`: they carry no information to compare.
inline std::string show(TypeStore& s, Solver& solver, TermId t) {
    t = solver.zonk(t);
    const Term term = s.term(t);
    switch (term.kind) {
    case TermKind::unknown:
        return "unknown";
    case TermKind::var:
        return "?";
    case TermKind::prim:
    case TermKind::statics:
    case TermKind::external:
        return std::string(s.name(term.name));
    case TermKind::table:
        return "table";
    case TermKind::foreign:
        return show(s, solver, s.args(t)[0]) + "." + std::string(s.name(term.name));
    case TermKind::nominal:
    case TermKind::function:
    case TermKind::record:
    case TermKind::union_: {
        std::string out = term.kind == TermKind::nominal ? std::string(s.name(term.name)) : "fn";
        out += "<";
        for (const auto a : s.args(t)) {
            out += show(s, solver, a) + ",";
        }
        return out + ">";
    }
    }
    return "?";
}

// Solves `constraints` in `order`; returns every variable rendered.
inline std::vector<std::string> solve_order(TypeStore& s, const std::vector<TermId>& vars,
                                            const std::vector<Constraint>& constraints,
                                            const std::vector<std::size_t>& order) {
    Solver solver(s, kDefaultBudget);
    for (const auto i : order) {
        solver.add(constraints[i]);
    }
    solver.solve();
    std::vector<std::string> out;
    for (const auto v : vars) {
        out.push_back(show(s, solver, v));
    }
    return out;
}

// One balanced subterm of `s` starting at `i`: `?`, `unknown`, `Name<...>`.
inline std::size_t skip_term(std::string_view s, std::size_t i) {
    int depth = 0;
    for (; i < s.size(); ++i) {
        if (s[i] == '<') {
            ++depth;
        } else if (s[i] == '>') {
            if (--depth == 0) {
                return i + 1;
            }
        } else if (s[i] == ',' && depth == 0) {
            return i;
        }
    }
    return i;
}

// Two renderings agree wherever both know something: `unknown` (a conflict
// made it so) and `?` (nothing bound it) match any subterm; nothing else may
// differ.
inline bool compatible(std::string_view a, std::string_view b) {
    std::size_t i = 0;
    std::size_t k = 0;
    auto wildcard = [](std::string_view s, std::size_t at) -> std::size_t {
        if (s.substr(at).starts_with("unknown")) {
            return 7;
        }
        return s.substr(at).starts_with("?") ? 1 : 0;
    };
    while (i < a.size() && k < b.size()) {
        if (const auto w = wildcard(a, i); w != 0) {
            i += w;
            k = skip_term(b, k);
        } else if (const auto x = wildcard(b, k); x != 0) {
            k += x;
            i = skip_term(a, i);
        } else if (a[i] == b[k]) {
            ++i;
            ++k;
        } else {
            return false;
        }
    }
    return i == a.size() && k == b.size();
}

} // namespace ulsp::analysis::types::test

#endif // ULSP_TESTS_ANALYSIS_TYPES_SOLVER_SUPPORT_HPP
