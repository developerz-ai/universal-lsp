// Which of the names declared in many scopes holds at one place, and that asking
// does not read the scopes beside it.
#include "analysis/support/scoped_rows.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string_view>
#include <vector>

namespace {

using ulsp::analysis::ScopedRows;
using Rows = ScopedRows<std::string_view>;

std::vector<std::uint32_t> around(const Rows& rows, std::string_view name, std::uint32_t at) {
    std::vector<std::uint32_t> out;
    rows.around(name, at, [&](const auto& entry) {
        out.push_back(entry.row);
        return true;
    });
    return out;
}

TEST(ScopedRows, TheInnermostComesFirst) {
    Rows rows;
    rows.add("f", 10, 50, 1);
    rows.add("f", 0, Rows::kOpen, 0);
    rows.add("f", 20, 30, 2);
    rows.add("f", 32, 40, 3);
    rows.add("f", 60, 70, 4);
    rows.add("g", 0, 25, 5);
    rows.index();
    using Found = std::vector<std::uint32_t>;
    EXPECT_EQ(around(rows, "f", 25), (Found{2, 1, 0}));
    EXPECT_EQ(around(rows, "f", 30), (Found{1, 0})) << "an end is not inside";
    EXPECT_EQ(around(rows, "f", 45), (Found{1, 0}));
    EXPECT_EQ(around(rows, "f", 55), Found{0});
    EXPECT_EQ(around(rows, "f", Rows::kOpen), Found{0});
    EXPECT_EQ(around(rows, "g", 25), Found{});
    EXPECT_EQ(around(rows, "h", 25), Found{});
    EXPECT_EQ(around(Rows{}, "f", 0), Found{});
}

TEST(ScopedRows, TwoInOneScopeAreBothFound) {
    Rows rows;
    rows.add("f", 10, 50, 1);
    rows.add("f", 10, 50, 2);
    rows.index();
    EXPECT_EQ(around(rows, "f", 10).size(), 2U);
}

// 10 000 functions side by side that each declare a `T`: each `T` in them asks.
TEST(ScopedRows, ScopesSideBySideAreNotRead) {
    Rows rows;
    constexpr std::uint32_t siblings = 10'000;
    rows.add("T", 0, Rows::kOpen, siblings);
    for (std::uint32_t i = 0; i < siblings; ++i) {
        rows.add("T", (i * 10) + 1, (i * 10) + 9, i);
    }
    rows.index();
    const auto look = [&](std::uint32_t at) {
        return rows.around("T", at, [](const auto&) { return true; });
    };
    for (const std::uint32_t i : {0U, 1U, siblings / 2, siblings - 1}) {
        EXPECT_EQ(look((i * 10) + 5), 2U) << "inside " << i;
        EXPECT_EQ(look((i * 10) + 9), 2U) << "after " << i;
    }
}

} // namespace
