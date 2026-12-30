// A type is as deep as a file is long, `const b = [a]; const c = [b]; ...`, and a thread's stack is
// not: what looks into one goes there in a loop. limits_test.cpp asks the same of whole files.
#include "../small_stack.hpp"
#include "engine/core/arena.hpp"
#include "solver_support.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis::types;
using namespace ulsp::analysis::types::test;

#if defined(ULSP_CORE_ASAN)
constexpr std::size_t kStack = std::size_t{448} * 1024U; // redzones around every frame
#else
constexpr std::size_t kStack = std::size_t{320} * 1024U;
#endif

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
