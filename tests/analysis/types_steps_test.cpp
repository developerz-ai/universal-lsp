// What the type solver does beside the steps that its own budget counts: how it looks things up
// meanwhile, in steps of the code (steps.hpp).
#include "steps.hpp"
#include "types/solver_support.hpp"

#include <gtest/gtest.h>

#include <vector>

namespace {

using namespace ulsp::analysis::types;

// `f = (a, b, ..) => f`: each type that is reached from `f` is asked whether it leads back.
TEST(TypesSteps, WhatATypeThatHoldsItselfReachesIsLookedUp) {
    const auto cost = [](int n) {
        TypeStore s;
        Solver solver(s, kDefaultBudget);
        const auto f = s.fresh_var(0);
        std::vector<TermId> parameters;
        for (int i = 0; i < n; ++i) {
            parameters.push_back(s.fresh_var(0));
        }
        solver.add(test::eq(f, s.function(parameters, f)));
        const auto steps = ulsp::test::steps_of([&] { solver.solve(); });
        EXPECT_EQ(solver.errors().size(), 1U);
        EXPECT_FALSE(solver.exhausted());
        return steps;
    };
    EXPECT_LE(ulsp::test::growth(cost, 1000), ulsp::test::linear);
}

} // namespace
