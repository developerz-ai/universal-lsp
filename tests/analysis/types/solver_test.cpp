// The solver on hand-built constraints: the occurs check, the step budget,
// conflicts degrading to unknown, let-generalization, and order independence.
#include "../small_stack.hpp"
#include "engine/core/arena.hpp"
#include "engine/core/error.hpp"
#include "solver_support.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <string>

namespace {

using namespace ulsp::analysis::types;
using namespace ulsp::analysis::types::test;

TEST(TypesSolver, OccursCheckRejectsAnInfiniteTypeWithoutHanging) {
    TypeStore s;
    Solver solver(s, kDefaultBudget);
    const auto t = s.fresh_var(0);
    const std::vector<TermId> args{t};
    const auto list_of_t = s.nominal(s.intern("List"), args);
    solver.add(eq(t, list_of_t)); // T = List<T>
    solver.solve();
    ASSERT_EQ(solver.errors().size(), 1U);
    EXPECT_EQ(solver.errors()[0].kind, ErrorKind::infinite);
    EXPECT_EQ(show(s, solver, t), "unknown");
    EXPECT_FALSE(solver.exhausted());
}

TEST(TypesStore, AnEmptyRecordAfterOtherTermsHasNoLabelsAndHashConses) {
    // `{}` consed after a function type: its label range starts past every
    // label stored so far. Reading it (and hash-consing a second `{}` against
    // it) must see an empty range, not read out of bounds.
    TypeStore s;
    const std::vector<TermId> params{s.prim("number")};
    (void)s.function(params, s.prim("string"));
    const auto empty = s.record({}, {});
    EXPECT_TRUE(s.labels(empty).empty());
    EXPECT_EQ(s.record({}, {}), empty);
    const std::vector<Sym> labels{s.intern("n")};
    const std::vector<TermId> types{s.prim("number")};
    const auto one = s.record(labels, types);
    ASSERT_EQ(s.labels(one).size(), 1U);
    EXPECT_EQ(s.name(s.labels(one)[0]), "n");
    EXPECT_TRUE(s.labels(s.record({}, {})).empty());
}

TEST(TypesStore, ARecordWithMoreLabelsThanTypesFailsLoudly) {
    TypeStore s;
    const std::vector<Sym> labels{s.intern("a"), s.intern("b")};
    const std::vector<TermId> types{s.prim("number")};
    EXPECT_THROW((void)s.record(labels, types), ulsp::core::InvariantError);
}

TEST(TypesSolver, OccursCheckSeesThroughBoundVariables) {
    TypeStore s;
    Solver solver(s, kDefaultBudget);
    const auto a = s.fresh_var(0);
    const auto b = s.fresh_var(0);
    const auto list = s.intern("List");
    const std::vector<TermId> of_b{b};
    const std::vector<TermId> of_a{a};
    solver.add(eq(a, s.nominal(list, of_b))); // a = List<b>
    solver.add(eq(b, s.nominal(list, of_a))); // b = List<a>: a = List<List<a>>
    solver.solve();
    ASSERT_FALSE(solver.errors().empty());
    EXPECT_EQ(solver.errors()[0].kind, ErrorKind::infinite);
    // Whatever survives is finite: zonk terminates and nothing is a lie.
    EXPECT_NE(show(s, solver, a), "");
}

TEST(TypesSolver, AnExhaustedBudgetMakesEveryTypeUnknown) {
    TypeStore s;
    Solver solver(s, 50);
    const auto number = s.prim("number");
    std::vector<TermId> vars;
    for (int i = 0; i < 100; ++i) {
        vars.push_back(s.fresh_var(0));
    }
    for (std::size_t i = 0; i + 1 < vars.size(); ++i) {
        solver.add(eq(vars[i], vars[i + 1]));
    }
    solver.add(eq(vars.front(), number));
    solver.solve();
    EXPECT_TRUE(solver.exhausted());
    EXPECT_EQ(show(s, solver, vars.back()), "unknown");
    EXPECT_EQ(show(s, solver, number), "unknown");
}

TEST(TypesSolver, AnExponentialTermIsBoundedByTheBudget) {
    // x0 = Pair<x1, x1>, x1 = Pair<x2, x2>, ...: a DAG whose tree is 2^n
    // nodes. The solver's walks are bounded; with a tight budget it gives up.
    TypeStore s;
    Solver solver(s, 10'000);
    const auto pair = s.intern("Pair");
    std::vector<TermId> xs;
    for (int i = 0; i < 64; ++i) {
        xs.push_back(s.fresh_var(0));
    }
    for (std::size_t i = 0; i + 1 < xs.size(); ++i) {
        const std::vector<TermId> args{xs[i + 1], xs[i + 1]};
        solver.add(eq(xs[i], s.nominal(pair, args)));
    }
    // And a second copy unified with the first: a deep, wide unification.
    std::vector<TermId> ys;
    for (int i = 0; i < 64; ++i) {
        ys.push_back(s.fresh_var(0));
    }
    for (std::size_t i = 0; i + 1 < ys.size(); ++i) {
        const std::vector<TermId> args{ys[i + 1], ys[i + 1]};
        solver.add(eq(ys[i], s.nominal(pair, args)));
    }
    solver.add(eq(xs.front(), ys.front()));
    solver.solve();
    EXPECT_LE(solver.steps(), 10'001U);
    (void)show(s, solver, xs.front()); // zonk is depth-capped: returns
}

TEST(TypesSolver, AConflictMakesTheVariablesUnknownNotOneSide) {
    TypeStore s;
    Solver solver(s, kDefaultBudget);
    const auto x = s.fresh_var(0);
    const auto y = s.fresh_var(0);
    const auto z = s.fresh_var(0);
    solver.add(eq(x, s.prim("number")));
    solver.add(eq(y, x));
    solver.add(eq(x, s.prim("string")));
    solver.add(eq(z, s.prim("number")));
    solver.solve();
    EXPECT_EQ(show(s, solver, x), "unknown");
    EXPECT_EQ(show(s, solver, y), "unknown");
    EXPECT_EQ(show(s, solver, z), "number");
    ASSERT_EQ(solver.errors().size(), 1U);
    EXPECT_EQ(solver.errors()[0].kind, ErrorKind::mismatch);
}

TEST(TypesSolver, AValueNeverRewritesADeclaredType) {
    TypeStore s;
    Solver solver(s, kDefaultBudget);
    const auto slot = s.fresh_var(0);
    solver.add(eq(slot, s.nominal(s.intern("Base"))));
    solver.add(flow(s.nominal(s.intern("Circle")), slot)); // a subclass value
    const auto open = s.fresh_var(0);
    solver.add(flow(s.prim("number"), open)); // an unknown slot takes the value's type
    solver.solve();
    EXPECT_EQ(show(s, solver, slot), "Base<>");
    EXPECT_EQ(show(s, solver, open), "number");
    EXPECT_TRUE(solver.errors().empty());
}

TEST(TypesSolver, AValueTakesNothingFromADeclaredTypeNorGivesItAnything) {
    // const rows: List<Low> = bases; const all: List<unknown> = bases; const open = [];
    TypeStore s;
    Solver solver(s, kDefaultBudget);
    const auto of = [&](TermId element) {
        return s.nominal(s.intern("List"), std::vector<TermId>{element});
    };
    const auto bases = s.fresh_var(0);
    const auto rows = s.fresh_var(0);
    const auto all = s.fresh_var(0);
    const auto element = s.fresh_var(0);
    solver.add(eq(bases, of(s.nominal(s.intern("Base")))));
    solver.add(eq(rows, of(s.nominal(s.intern("Low")))));
    solver.add(eq(all, of(s.unknown())));
    solver.add(flow(bases, rows));
    solver.add(flow(bases, all));
    solver.add(flow(of(element), rows)); // it says what an empty list holds
    solver.solve();
    EXPECT_EQ(show(s, solver, bases), "List<Base<>,>");
    EXPECT_EQ(show(s, solver, rows), "List<Low<>,>");
    EXPECT_EQ(show(s, solver, element), "Low<>");
    // And no longer, once another one says otherwise.
    solver.add(flow(of(element), bases));
    solver.solve();
    EXPECT_EQ(show(s, solver, element), "unknown");
    EXPECT_EQ(show(s, solver, bases), "List<Base<>,>");
}

TEST(TypesSolver, LetGeneralizationGivesEachUseItsOwnInstance) {
    TypeStore s;
    Solver solver(s, kDefaultBudget);
    const auto id = s.fresh_var(1);
    solver.enter();
    const auto x = s.fresh_var(solver.level());
    const std::vector<TermId> params{x};
    solver.add(eq(id, s.function(params, x))); // id = fun(x): x
    solver.leave();
    const auto scheme = solver.generalize(id);
    ASSERT_EQ(scheme.quantified.size(), 1U);

    const auto r1 = s.fresh_var(0);
    const auto r2 = s.fresh_var(0);
    const std::vector<TermId> num{s.prim("number")};
    const std::vector<TermId> str{s.prim("string")};
    solver.add_call(solver.instantiate(scheme), num, r1, here("call"));
    solver.add_call(solver.instantiate(scheme), str, r2, here("call"));
    solver.solve();
    EXPECT_EQ(show(s, solver, r1), "number");
    EXPECT_EQ(show(s, solver, r2), "string");
    EXPECT_TRUE(solver.errors().empty());
}

TEST(TypesSolver, AVariableUnifiedWithAnOuterOneIsNotGeneralized) {
    TypeStore s;
    Solver solver(s, kDefaultBudget);
    const auto outer = s.fresh_var(0);
    const auto f = s.fresh_var(1);
    solver.enter();
    const auto x = s.fresh_var(solver.level());
    solver.add(eq(x, outer)); // x escapes into the enclosing scope
    const std::vector<TermId> params{x};
    solver.add(eq(f, s.function(params, x)));
    solver.leave();
    EXPECT_TRUE(solver.generalize(f).quantified.empty());
}

// Random constraint sets over a fixed pool of terms: solving them in any
// order gives the same types and the same variable partition.
struct RandomSet {
    TypeStore store;
    std::vector<TermId> vars;
    std::vector<Constraint> constraints;

    explicit RandomSet(std::uint32_t seed) {
        std::mt19937 rng(seed);
        auto pick = [&rng](std::size_t n) {
            return std::uniform_int_distribution<std::size_t>(0, n - 1)(rng);
        };
        for (int i = 0; i < 12; ++i) {
            vars.push_back(store.fresh_var(0));
        }
        const auto list = store.intern("List");
        const auto pair = store.intern("Pair");
        auto term = [&]() -> TermId {
            switch (pick(6)) {
            case 0:
                return store.prim(pick(2) == 0 ? "number" : "string");
            case 1: {
                const std::vector<TermId> a{vars[pick(vars.size())]};
                return store.nominal(list, a);
            }
            case 2: {
                const std::vector<TermId> a{vars[pick(vars.size())], vars[pick(vars.size())]};
                return store.nominal(pair, a);
            }
            case 3: {
                const std::vector<TermId> p{vars[pick(vars.size())]};
                return store.function(p, vars[pick(vars.size())]);
            }
            default:
                return vars[pick(vars.size())];
            }
        };
        // From sparse (mostly conflict-free) to dense (mostly conflicting).
        const auto count = 4 + seed % 11;
        for (std::uint32_t i = 0; i < count; ++i) {
            // Sequenced: argument evaluation order differs between compilers.
            const auto lhs = vars[pick(vars.size())];
            auto c = eq(lhs, term());
            if (pick(4) == 0) {
                c.kind = ConstraintKind::flows;
            }
            constraints.push_back(c);
        }
    }
};

struct Solved {
    std::vector<std::string> types;
    std::string partition;
    bool errors = false;
};

Solved solve_in_order(std::uint32_t seed, std::uint32_t shuffle) {
    RandomSet set(seed);
    std::vector<std::size_t> order(set.constraints.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        order[i] = i;
    }
    std::mt19937 rng(shuffle);
    std::ranges::shuffle(order, rng);
    Solver solver(set.store, kDefaultBudget);
    for (const auto i : order) {
        solver.add(set.constraints[i]);
    }
    solver.solve();
    Solved out;
    out.errors = !solver.errors().empty();
    for (std::size_t i = 0; i < set.vars.size(); ++i) {
        out.types.push_back(show(set.store, solver, set.vars[i]));
        for (std::size_t k = 0; k < i && out.types[i] == "?"; ++k) {
            if (set.store.find(set.store.term(set.vars[i]).name) ==
                set.store.find(set.store.term(set.vars[k]).name)) {
                out.partition += std::to_string(i) + "=" + std::to_string(k) + " ";
            }
        }
    }
    return out;
}

TEST(TypesSolver, ShuffledConstraintOrderGivesTheSameResult) {
    int exact = 0;
    for (std::uint32_t seed = 1; seed <= 300; ++seed) {
        const auto expected = solve_in_order(seed, 0);
        for (std::uint32_t shuffle = 1; shuffle <= 8; ++shuffle) {
            const auto got = solve_in_order(seed, shuffle);
            if (!expected.errors && !got.errors) {
                // No conflict: the most general solution, whatever the order.
                ASSERT_EQ(got.types, expected.types) << "seed " << seed << ", shuffle " << shuffle;
                ASSERT_EQ(got.partition, expected.partition) << "seed " << seed;
                continue;
            }
            // A conflict breaks a cycle or a clash somewhere, and where it is
            // broken (or whether an unknown absorbs it first) may move with the
            // order; no order may contradict another.
            for (std::size_t v = 0; v < got.types.size(); ++v) {
                ASSERT_TRUE(compatible(got.types[v], expected.types[v]))
                    << "seed " << seed << ", shuffle " << shuffle << ", var " << v << ": "
                    << got.types[v] << " vs " << expected.types[v];
            }
        }
        exact += expected.errors ? 0 : 1;
    }
    EXPECT_GT(exact, 60) << "too few conflict-free sets: the generator no longer tests exact order "
                            "independence";
}

// `if (n === 1) return x; if (n === 2) return y; return new Row();`, where nothing says what `x`
// and `y` are: no Row, though the function gives one too.
TEST(TypesSolver, WhatIsReturnedBesideAnotherIsNotOfItsType) {
    TypeStore s;
    Solver solver(s, kDefaultBudget);
    const std::vector<TermId> values{s.fresh_var(0), s.fresh_var(0), s.nominal(s.intern("Row"))};
    const auto result = s.fresh_var(0);
    solver.agree(values, result, here(), true);
    solver.solve();
    solver.finish();
    EXPECT_EQ(show(s, solver, values[0]), "?");
    EXPECT_EQ(show(s, solver, values[1]), "?");
    EXPECT_EQ(show(s, solver, result), "?");
}

TEST(TypesSolver, TwoFunctionsThatGiveEachOthersValueGiveOneType) {
    // `other` is a value of the second that nothing says: it learns nothing of the first's Row.
    for (const bool other : {false, true}) {
        TypeStore s;
        Solver solver(s, kDefaultBudget);
        const auto row = s.nominal(s.intern("Row"));
        const auto first = s.fresh_var(0);
        const auto second = s.fresh_var(0);
        const auto unknown = s.fresh_var(0);
        solver.agree(std::vector<TermId>{second, row}, first, here(), true);
        solver.agree(std::vector<TermId>{first, other ? unknown : row}, second, here(), true);
        solver.solve();
        solver.finish();
        EXPECT_EQ(show(s, solver, first), "Row<>");
        EXPECT_EQ(show(s, solver, unknown), "?");
    }
}

// `T` is another type for each caller, so no value says which, whatever comes first.
TEST(TypesSolver, ATypeParameterIsNoneOfTheTypesItMeets) {
    for (const auto& order : std::vector<std::vector<std::size_t>>{{0, 1}, {1, 0}}) {
        TypeStore s;
        Solver solver(s, kDefaultBudget);
        const auto t = s.fresh_var(0);
        const auto x = s.fresh_var(0);
        const auto written = s.fresh_var(0);
        solver.doubts().type_parameters.insert(s.term(t).name);
        solver.add(eq(written, t));
        const std::vector<Constraint> meets{eq(x, t), eq(x, s.nominal(s.intern("Row")))};
        for (const auto i : order) {
            solver.add(meets[i]);
            solver.solve();
        }
        EXPECT_EQ(show(s, solver, t), "unknown");
        EXPECT_EQ(show(s, solver, x), "unknown");
    }
    TypeStore s;
    Solver solver(s, kDefaultBudget);
    const auto t = s.fresh_var(0);
    solver.doubts().type_parameters.insert(s.term(t).name);
    solver.add(flow(s.nominal(s.intern("Row")), t)); // `held: T`, and a Row is written there
    solver.solve();
    solver.finish();
    EXPECT_EQ(show(s, solver, t), "?");
}

#if defined(ULSP_CORE_ASAN)
constexpr std::size_t kStack = std::size_t{448} * 1024U; // redzones around every frame
#else
constexpr std::size_t kStack = std::size_t{320} * 1024U;
#endif

// A type is as deep as a file is long, `const b = [a]; const c = [b]; ...`, and a thread's stack is
// not: what looks into one goes there in a loop.
TEST(TypesSolver, ATypeIsAsDeepAsItLikes) {
    constexpr int kDeep = 50'000;
    const auto row = [](TypeStore& s) { return s.nominal(s.intern("Row")); };
    ulsp::analysis::test::on_a_stack_of(kStack, [&] {
        TypeStore s;
        const auto null = s.prim("null");
        Solver solver(s, kDefaultBudget, {.nullish = {null}});
        const auto deepest = s.fresh_var(0);
        solver.add(eq(deepest, row(s)));
        auto last = deepest;
        for (int i = 0; i < kDeep; ++i) { // `Row | null`, or null, or null, ...
            const auto next = s.fresh_var(0);
            solver.add(eq(next, s.union_of(std::vector<TermId>{last, null})));
            last = next;
        }
        solver.solve();
        EXPECT_FALSE(solver.exhausted());
        EXPECT_EQ(solver.subject(last), row(s));
    });
    for (const std::string outer : {"Promise", "Array"}) {
        ulsp::analysis::test::on_a_stack_of(kStack, [&] {
            TypeStore s;
            Solver solver(s, kDefaultBudget,
                          {.array = s.intern("Array"),
                           .promise = s.intern("Promise"),
                           .nullish = {},
                           .copies = true});
            auto gives = row(s);
            for (int i = 0; i < kDeep; ++i) {
                const auto held = s.fresh_var(0);
                solver.add(eq(held, gives));
                gives = s.nominal(s.intern(outer), std::vector<TermId>{held});
            }
            const auto result = s.fresh_var(0);
            solver.add_call(s.function({}, gives), {}, result, here());
            solver.solve();
            EXPECT_FALSE(solver.exhausted()) << outer;
            const auto got = s.shallow(result);
            EXPECT_EQ(s.term(got).kind, TermKind::nominal) << outer;
            EXPECT_EQ(s.name(s.term(got).name), outer);
        });
    }
}

} // namespace
