// What wakes a parked constraint (wakeup.cpp), on hand-built constraints: each
// change that can decide it, asserted after solve() and before finish(), which
// wakes everything and would hide a missing wakeup. And what must not: a write
// to another member, a receiver's type arguments.
#include "solver_support.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis::types;
using namespace ulsp::analysis::types::test;

Constraint write(TermId object, Sym member, TermId value) {
    auto c = eq(object, value);
    c.kind = ConstraintKind::member_write;
    c.member = member;
    return c;
}

// A parked check waits on its sides' shapes: a poisoned source that meets
// Box<number> now shares the target's shape, and the check binds T.
TEST(TypesWakeup, APoisonedSourceThatGainsTheTargetsShapeWakesItsCheck) {
    TypeStore s;
    Solver solver(s, kDefaultBudget);
    const auto box = s.intern("Box");
    const auto source = s.fresh_var(0);
    const auto target = s.fresh_var(0);
    const auto t = s.fresh_var(0);
    solver.add(eq(source, s.prim("number")));
    solver.add(eq(source, s.prim("string"))); // poisoned: unknown, two shapes
    const std::vector<TermId> args{t};
    solver.add(eq(target, s.nominal(box, args)));
    solver.add(flow(source, target));
    solver.solve();
    ASSERT_EQ(show(s, solver, t), "?") << "no shape shared yet: the check parks";

    const std::vector<TermId> number{s.prim("number")};
    solver.add(eq(source, s.nominal(box, number)));
    solver.solve();
    EXPECT_EQ(show(s, solver, t), "number");
}

// A read of a field no write gave the table parks on it; the write wakes it.
TEST(TypesWakeup, AWriteOfTheFieldWakesAReadParkedOnTheTable) {
    TypeStore s;
    Solver solver(s, kDefaultBudget);
    const auto table = solver.new_table();
    const auto field = s.intern("field");
    const auto out = s.fresh_var(0);
    solver.add_read(table, field, out, here());
    solver.solve();
    ASSERT_EQ(show(s, solver, out), "?");

    solver.add(write(table, field, s.prim("number")));
    solver.solve();
    EXPECT_EQ(show(s, solver, out), "number");
}

// A class whose table is not known yet: binding the table wakes the read.
TEST(TypesWakeup, BindingAClassTableWakesAReadParkedOnIt) {
    TypeStore s;
    Solver solver(s, kDefaultBudget);
    const auto klass = s.intern("Account");
    const auto field = s.intern("deposit");
    const auto table = solver.new_table();
    const auto pending = s.fresh_var(0);
    solver.klass(klass).table = pending;
    solver.add(write(table, field, s.prim("number")));
    const auto out = s.fresh_var(0);
    solver.add_read(s.nominal(klass), field, out, here());
    solver.solve();
    ASSERT_EQ(show(s, solver, out), "?") << "the class has no table yet";

    solver.add(eq(pending, table));
    solver.solve();
    EXPECT_EQ(show(s, solver, out), "number");
}

// Before each solve, a read of a member nothing writes and a write of a new
// one. A write wakes the reads of its member only: woken by every new member,
// each solve retried every earlier read, and the steps grew with the square.
std::uint64_t write_steps(bool tables, int solves) {
    TypeStore s;
    Solver solver(s, kDefaultBudget);
    const auto klass = s.intern("Store");
    (void)solver.klass(klass);
    const auto receiver = tables ? solver.new_table() : s.nominal(klass);
    const auto missing = s.intern("missing");
    for (int i = 0; i < solves; ++i) {
        solver.add_read(receiver, missing, s.fresh_var(0), here());
        solver.add(write(receiver, s.intern("f" + std::to_string(i)), s.prim("number")));
        solver.solve();
    }
    EXPECT_FALSE(solver.exhausted());
    return solver.steps();
}

TEST(TypesWakeup, AWriteOfOneMemberLeavesTheReadsOfAnotherParked) {
    for (const bool tables : {false, true}) {
        const auto small = write_steps(tables, 100);
        const auto large = write_steps(tables, 400);
        // Linear is 4x; waking every read on the receiver was 13x.
        EXPECT_LT(large, 6 * small)
            << (tables ? "table" : "class") << ": " << small << " " << large;
    }
}

// Reads of a member no class has, through one C<A1..An>: what decides them is
// the receiver's shape and the classes searched, never its arguments. Parking
// on every argument made n reads cost n * n.
std::uint64_t argument_steps(int n) {
    TypeStore s;
    Solver solver(s, kDefaultBudget);
    const auto klass = s.intern("C");
    (void)solver.klass(klass);
    std::vector<TermId> args;
    args.reserve(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        args.push_back(s.prim("A" + std::to_string(i)));
    }
    const auto receiver = s.nominal(klass, args);
    const auto missing = s.intern("missing");
    for (int i = 0; i < n; ++i) {
        solver.add_read(receiver, missing, s.fresh_var(0), here());
    }
    solver.solve();
    EXPECT_FALSE(solver.exhausted());
    return solver.steps();
}

TEST(TypesWakeup, AMissingMemberReadDoesNotWatchTheReceiversArguments) {
    const auto small = argument_steps(100);
    const auto large = argument_steps(400);
    EXPECT_LT(large, 6 * small) << small << " " << large; // n * n: 16x
}

// Lowering the waiting constraints spends steps: a budget that runs out
// there drops the wakeup queues mid-loop, and lowering stops with them.
// Every budget up to the one that suffices ends in a scheme, never a crash.
TEST(TypesWakeup, ABudgetSpentWhileLoweringStopsTheLowering) {
    bool ran_out_while_lowering = false;
    for (std::uint64_t budget = 1; budget <= 16; ++budget) {
        TypeStore s;
        Solver solver(s, budget);
        solver.enter();
        const auto receiver = s.fresh_var(1);
        const auto out = s.fresh_var(1);
        solver.add_read(receiver, s.intern("missing"), out, here());
        solver.solve();
        const bool solved = !solver.exhausted();
        (void)solver.generalize(out);
        ran_out_while_lowering = ran_out_while_lowering || (solved && solver.exhausted());
        solver.leave();
    }
    EXPECT_TRUE(ran_out_while_lowering)
        << "no budget ran out in generalize: the test tests nothing";
}

} // namespace
