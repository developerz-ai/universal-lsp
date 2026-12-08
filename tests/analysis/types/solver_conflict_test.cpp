// How a conflict resolves, in every order: a conflict drops no equation, a
// clash below a constructor poisons that position, and the occurs check runs
// on every merge (solver.cpp, conflicts.cpp).
#include "solver_support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis::types;
using namespace ulsp::analysis::types::test;

TEST(TypesSolver, MergingTwoBoundClassesRunsTheOccursCheck) {
    // x = Box<q>, p = List<x>, q = List<z>, then p = q: the merge closes
    // x -> p -> x with no unbound variable bound on the way. Seen only from
    // the side whose binding survives the merge, the cycle used to stay, and
    // zonk unrolled it to the depth cap (sweep seed 7817).
    for (const bool flip : {false, true}) {
        TypeStore s;
        Solver solver(s, kDefaultBudget);
        const std::vector<TermId> v{s.fresh_var(0), s.fresh_var(0), s.fresh_var(0), s.fresh_var(0)};
        const auto [x, p, q, z] = std::array{v[0], v[1], v[2], v[3]};
        auto of = [&](std::string_view n, TermId a) {
            return s.nominal(s.intern(n), std::vector<TermId>{a});
        };
        solver.add(eq(x, of("Box", q)));
        solver.add(eq(p, of("List", x)));
        solver.add(eq(q, of("List", z)));
        solver.solve();
        solver.add(flip ? eq(q, p) : eq(p, q));
        solver.solve();
        ASSERT_FALSE(solver.errors().empty()) << "flip " << flip;
        EXPECT_EQ(solver.errors().back().kind, ErrorKind::infinite);
        EXPECT_EQ(show(s, solver, x), "unknown") << "flip " << flip;
        EXPECT_EQ(show(s, solver, p), "unknown") << "flip " << flip;
    }
}

TEST(TypesSolver, AConflictBelowAConstructorPoisonsThatPositionInEveryOrder) {
    // v = List<number>, v = List<string>, v = List<c>: c meets both prims
    // whichever equation comes last, so c is unknown in every order and v
    // keeps its constructor.
    std::vector<std::size_t> order{0, 1, 2};
    std::vector<std::string> first;
    do {
        TypeStore s;
        const std::vector<TermId> v{s.fresh_var(0), s.fresh_var(0)};
        const auto list = s.intern("List");
        auto of = [&](TermId a) { return s.nominal(list, std::vector<TermId>{a}); };
        const std::vector<Constraint> constraints{
            eq(v[0], of(s.prim("number"))), eq(v[0], of(s.prim("string"))), eq(v[0], of(v[1]))};
        const auto got = solve_order(s, v, constraints, order);
        EXPECT_EQ(got[0], "List<unknown,>");
        EXPECT_EQ(got[1], "unknown");
    } while (std::ranges::next_permutation(order).found);
}

TEST(TypesSolver, TwoValuesFlowingIntoOneOpenSlotDoNotRaceForIt) {
    // Neither value may win by being forced first.
    for (const auto& order : std::vector<std::vector<std::size_t>>{{0, 1}, {1, 0}}) {
        TypeStore s;
        const std::vector<TermId> v{s.fresh_var(0)};
        const std::vector<Constraint> constraints{flow(s.prim("number"), v[0]),
                                                  flow(s.prim("string"), v[0])};
        EXPECT_EQ(solve_order(s, v, constraints, order)[0], "unknown");
    }
}

TEST(TypesSolver, AnOccursConflictStillLinksWhatTheCycleEquates) {
    // Shuffle seed 281: v7 = fn<v6,v7> is infinite. Solved before
    // v7 = fn<v4,v1>, poisoning v7 used to drop that equation, so v4 and v6
    // never met and the flow v10 ~> v6 typed v6 as a List; solved after, v6
    // was v4's Pair. A conflict keeps every equation: v6 is v4 either way.
    // (v4 also lies on a cycle through v7's class, so whether it is unknown
    // or a Pair holding unknowns may still move with the order.)
    std::vector<std::vector<std::string>> results;
    // The solver pops equalities last-first: c9 before c2, then c2 before c9.
    const std::vector<std::vector<std::size_t>> orders{{0, 1, 2, 3, 4, 5, 6, 7, 8, 9},
                                                       {9, 0, 1, 3, 4, 5, 6, 7, 8, 2}};
    for (const auto& order : orders) {
        TypeStore s;
        std::vector<TermId> v;
        for (int i = 0; i < 12; ++i) {
            v.push_back(s.fresh_var(0));
        }
        const auto list = s.intern("List");
        const auto pair = s.intern("Pair");
        auto of = [&](Sym n, std::vector<TermId> a) { return s.nominal(n, a); };
        auto fn = [&](TermId p, TermId r) { return s.function(std::vector<TermId>{p}, r); };
        const std::vector<Constraint> constraints{
            eq(v[5], of(list, {v[1]})),  eq(v[1], of(list, {v[3]})),
            eq(v[7], fn(v[6], v[7])),    eq(v[10], of(list, {v[8]})),
            eq(v[9], of(list, {v[1]})),  eq(v[4], of(pair, {v[9], v[3]})),
            flow(v[10], v[6]),           flow(v[4], of(pair, {v[2], v[7]})),
            eq(v[11], s.prim("number")), eq(v[7], fn(v[4], v[1]))};
        results.push_back(solve_order(s, v, constraints, order));
        EXPECT_EQ(s.find(s.term(v[4]).name), s.find(s.term(v[6]).name));
        EXPECT_EQ(results.back()[7], "unknown");
        EXPECT_FALSE(results.back()[6].starts_with("List")) << results.back()[6];
    }
    for (std::size_t i = 0; i < results[0].size(); ++i) {
        EXPECT_TRUE(compatible(results[0][i], results[1][i]))
            << "v" << i << ": " << results[0][i] << " vs " << results[1][i];
    }
}

} // namespace
