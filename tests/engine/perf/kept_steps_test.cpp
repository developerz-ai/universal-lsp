// What `keep` costs a move that writes one long file, counted in steps (steps.hpp): a barrel has a
// line for each module, and counting the lines before each of them read it as often.
#include "../index/index_fixture.hpp"
#include "engine/edit/move_plan.hpp"
#include "mcp/tools/kept_edits.hpp"
#include "steps.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

namespace ulsp::test {
namespace {

class KeptSteps : public IndexFixture {};

TEST_F(KeptSteps, WhatIsKeptIsLookedUpInOneReadingOfTheFile) {
    fs::remove_all(repo());
    spit(repo() / "barrel.ts", "export {};\n");
    const auto index = open(options(scratch_.path() / "cache"));
    const auto snap = index->settle().snapshot;
    const auto cost = [&](int lines) {
        edit::ImportEdits edits;
        const std::string line = "export * from \"./till\";\n";
        for (int i = 0; i < lines; ++i) {
            const auto begin = static_cast<std::uint32_t>(edits.text.size());
            edits.edits.push_back({begin, begin + 1, "e"});
            edits.text += line;
        }
        edit::MovePlan plan;
        plan.files.push_back(std::move(edits));
        const mcp::detail::Keep keep(repo(), {"barrel.ts:2", "barrel.ts:3"});
        std::size_t left = 0;
        const auto taken = steps_of([&] { left = mcp::detail::leave_kept(*snap, keep, plan); });
        EXPECT_EQ(left, 2U);
        EXPECT_EQ(plan.files.at(0).edits.size(), static_cast<std::size_t>(lines) - 2);
        return taken;
    };
    EXPECT_LE(growth(cost, 200), linear);
}

} // namespace
} // namespace ulsp::test
