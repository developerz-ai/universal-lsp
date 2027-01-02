// Answer-size invariants: never above the cap, tiers monotonic in repo size,
// truncation always marked; and the pure pieces (estimator, greedy fill,
// source runs and fences) exhaustively at their edges.
#include "engine/render/budget.hpp"
#include "engine/render/source_block.hpp"
#include "engine/render/text_frame.hpp"
#include "mcp/tools/explore_source.hpp"
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::render;

TEST(EngineMcpBudget, TiersAreCodegraphsAndMonotonic) {
    EXPECT_EQ(tier_for(0).chars, 13000U);
    EXPECT_EQ(tier_for(149).files, 4U);
    EXPECT_EQ(tier_for(150).chars, 18000U);
    EXPECT_EQ(tier_for(499).files, 5U);
    EXPECT_EQ(tier_for(500).chars, 24000U);
    EXPECT_EQ(tier_for(1'000'000).files, 8U);
    BudgetTier prev = tier_for(0);
    for (std::size_t n = 1; n < 2000; ++n) {
        const auto t = tier_for(n);
        EXPECT_GE(t.chars, prev.chars) << n;
        EXPECT_GE(t.files, prev.files) << n;
        EXPECT_LE(t.chars, max_budget_chars) << n;
        prev = t;
    }
}

TEST(EngineMcpBudget, RequestedBudgetsAreClamped) {
    EXPECT_EQ(resolve_budget(std::nullopt, tier_for(10)), 13000U);
    EXPECT_EQ(resolve_budget(1, tier_for(10)), min_budget_chars);
    EXPECT_EQ(resolve_budget(1'000'000, tier_for(10)), max_budget_chars);
    EXPECT_EQ(resolve_budget(5000, tier_for(10)), 5000U);
}

TEST(EngineMcpBudget, TokenEstimateIsCeilOfBytesOver3Point6) {
    EXPECT_EQ(estimate_tokens(0), 0U);
    EXPECT_EQ(estimate_tokens(1), 1U);
    EXPECT_EQ(estimate_tokens(18), 5U);
    EXPECT_EQ(estimate_tokens(19), 6U);
    EXPECT_EQ(estimate_tokens(36000), 10000U);
}

TEST(EngineMcpBudget, GreedyFillPrefersDensityAndNeverOverfills) {
    const std::vector<Candidate> items{{10, 1000}, {9, 100}, {1, 50}, {100, 5000}};
    const auto chosen = greedy_fill(items, 1200);
    EXPECT_EQ(chosen, (std::vector<std::size_t>{0, 1, 2}));
    EXPECT_TRUE(greedy_fill(items, 10).empty());
    for (std::size_t cap = 0; cap < 7000; cap += 37) {
        std::size_t used = 0;
        for (const auto i : greedy_fill(items, cap)) {
            used += items[i].chars;
        }
        EXPECT_LE(used, cap);
    }
}

TEST(EngineMcpBudget, BestFillTakesTheBestWhateverItIsAndThenWhatFits) {
    const std::vector<Candidate> items{{1, 50}, {9, 400}, {10, 1000}, {8, 200}};
    EXPECT_EQ(best_fill(items, 1250), (std::vector<std::size_t>{0, 2, 3}));
    EXPECT_EQ(best_fill(items, 100), std::vector<std::size_t>{2});
    EXPECT_EQ(best_fill(items, 0), std::vector<std::size_t>{2});
    EXPECT_TRUE(best_fill({}, 100).empty());
}

// An agent that does not read whether a list of uses is whole searches the text for them again:
// that line outlives the places above it, and never says of a cut list that it is all.
TEST(EngineMcpBudget, UsesKeepTheirLastLineAndItStaysTrue) {
    using ulsp::mcp::detail::fit_uses;
    std::string places;
    for (int i = 10; i < 30; ++i) {
        places += "- app/desk.py:" + std::to_string(i) + " in `desk`: `return open_till(1)`\n";
    }
    const std::string till = "**Uses of `open_till`** (20)\n\n" + places +
                             "- that is all 20; unexplained: 1 use of the name: app/x.py:3\n\n";
    const std::string shut = "**Uses of `shut`** at lib/a.py (2; 1 in tests)\n\n- lib/b.py:3,9\n"
                             "- tests: tests/b_test.py:4\n- that is all 2; unexplained: none\n\n";
    const std::string plain = "**Uses of `lift`** (1)\n\n- lib/c.py:3 in `up`: `lift()`\n\n";
    const std::string all = till + shut + plain;
    EXPECT_EQ(fit_uses(all, all.size()), all);
    for (std::size_t room = 0; room < all.size(); ++room) {
        SCOPED_TRACE(room);
        const std::string cut = fit_uses(all, room);
        const auto has = [&](std::string_view text) { return cut.find(text) != std::string::npos; };
        EXPECT_TRUE(cut.starts_with("**Uses of `open_till`** (20)\n\n- ")) << cut;
        EXPECT_TRUE(has("; unexplained: 1 use of the name: app/x.py:3\n\n")) << cut;
        EXPECT_EQ(has("- that is all 20;"), has("- app/desk.py:29 in")) << cut;
        EXPECT_NE(has("- that is all 20;"),
                  has("- cut to the budget: `relations` with direction references has all 20;"))
            << cut;
        EXPECT_EQ(has("- that is all 2;"), has("- tests: tests/b_test.py:4\n")) << cut;
        EXPECT_TRUE(has("**Uses of `shut`**") || has("The budget leaves out the uses of `shut`"))
            << cut;
        EXPECT_TRUE(has("`lift`")) << cut;
        if (room > 600) { // the two lines of the first, the names of the others
            EXPECT_LE(cut.size(), room + 200) << cut;
        }
    }
    EXPECT_EQ(fit_uses("", 0), "");
}

// A section that names another one for some of its places has them as long as that one does. The
// room that a long line leaves is enough for the short one that names it.
TEST(EngineMcpBudget, UsesThatAnotherSectionListsAreNotAllWhereThatOneIsCut) {
    std::string places;
    for (int i = 10; i < 20; ++i) {
        places += "- app/desk.py:" + std::to_string(i) + " in `desk` (uncertain): `x.open(" +
                  std::string(150, 'a') + ")`\n";
    }
    for (const std::string name : {"`open`", "`Vector.**`"}) { // Ruby's operator has the stars too
        const std::string till = "**Uses of " + name +
                                 "** at a.py (10; 10 uncertain, each 1 of 2 fits)\n\n" + places +
                                 "- that is all 10; unexplained: none\n\n";
        const std::string gate = "**Uses of " + name +
                                 "** at b.py (11; 10 uncertain)\n\n- c.py:3\n"
                                 "- 10 of the uncertain uses of " +
                                 name +
                                 " at a.py: each may mean this one too\n"
                                 "- that is all 11; unexplained: none\n\n";
        const std::string all = till + gate;
        EXPECT_EQ(ulsp::mcp::detail::fit_uses(all, all.size()), all);
        std::size_t named = 0;
        for (std::size_t room = 0; room < all.size(); ++room) {
            SCOPED_TRACE(name + " " + std::to_string(room));
            const std::string cut = ulsp::mcp::detail::fit_uses(all, room);
            const auto has = [&](std::string_view text) {
                return cut.find(text) != std::string::npos;
            };
            EXPECT_FALSE(has("- that is all 11;")) << cut;
            EXPECT_TRUE(has(name + "** at b.py") ||
                        has("The budget leaves out the uses of " + name + ":"))
                << cut;
            if (has("- 10 of the uncertain uses of")) {
                ++named;
                EXPECT_TRUE(
                    has("- cut to the budget: `relations` with direction references has all 11;"))
                    << cut;
            }
        }
        EXPECT_GT(named, 0U) << "the first is never named, so nothing was tested";
    }
}

TEST(EngineMcpBudget, TheBlastRadiusKeepsItsFirstLineAndCountsTheRest) {
    using ulsp::mcp::detail::fit_blast;
    const std::string head = "**Blast radius**\n\n- `a` (a.py:1) — 1 caller\n";
    const std::string rest = "- `b` (b.py:1) — 1 caller\n- `c` (c.py:1) — 1 caller\n";
    EXPECT_EQ(fit_blast(head + rest, 1000), head + rest);
    EXPECT_EQ(fit_blast(head + rest, 0), head + "- +2 more\n");
    EXPECT_EQ(fit_blast(head + rest, head.size() + rest.size() - 1),
              head + rest.substr(0, rest.size() / 2) + "- +1 more\n");
}

// The one line of a hub, with the tests that run it, was longer than all that the answer may have:
// the source that was asked for had no room.
TEST(EngineMcpBudget, AFirstLineThatIsTooLongGivesUpItsLastParts) {
    using ulsp::mcp::detail::fit_blast;
    const std::string head = "**Blast radius**\n\n";
    const std::string users = "- `a` (a.py:1) — 80 callers in `b.py`, `c.py` +30 more";
    std::string tests = "; unexplained: 1 use of the name: d.py:3; tests: ";
    for (int i = 0; i < 60; ++i) {
        tests += "`tests/a_test_with_a_name_" + std::to_string(i) + ".py`, ";
    }
    const std::string line = users + tests + "+9 more  #abcdef\n";
    EXPECT_EQ(fit_blast(head + line, 5000), head + line);
    const auto cut = fit_blast(head + line, 400);
    EXPECT_EQ(cut, head + users +
                       "; unexplained: 1 use of the name: d.py:3; cut to the budget: `impact` has "
                       "the rest  #abcdef\n");
    EXPECT_EQ(fit_blast(head + line, 0), cut) << "who uses it is never cut";
    EXPECT_EQ(fit_blast(head + line + "- `b` (b.py:1) — 1 caller\n", 400), cut + "- +1 more\n");
}

TEST(EngineMcpBudget, EnforceCapNeverExceedsAndMarksTheCut) {
    std::string text;
    for (int i = 0; i < 400; ++i) {
        text += "line " + std::to_string(i) + " with some words\n";
    }
    for (std::size_t cap = 0; cap < text.size() + 10; cap += 97) {
        const auto out = enforce_cap(text, cap);
        EXPECT_LE(out.size(), cap) << cap;
        if (cap < text.size() && cap > 100) {
            EXPECT_NE(out.find("[truncated: "), std::string::npos) << cap;
        }
    }
    EXPECT_EQ(enforce_cap(text, text.size()), text);
}

TEST(EngineMcpBudget, SourceLinesHandleCrlfEmojiAndNoFinalNewline) {
    const auto src = SourceFile::from_text("a\r\nb 😀\n\nlast");
    ASSERT_EQ(src.line_count(), 4U);
    EXPECT_EQ(src.line(1), "a");
    EXPECT_EQ(src.line(2), "b 😀");
    EXPECT_EQ(src.line(3), "");
    EXPECT_EQ(src.line(4), "last");
    EXPECT_EQ(src.line(5), "");
    EXPECT_EQ(src.line_start(2), 3U);
    EXPECT_EQ(SourceFile::from_text("").line_count(), 0U);
    EXPECT_EQ(SourceFile::from_text("x\n").line_count(), 1U);
}

TEST(EngineMcpBudget, FencedRunsGapAndTruncateExplicitly) {
    const auto src = SourceFile::from_text("1\n2\n3\n4\n5\n6\n7\n8\n9\n10\n");
    bool truncated = false;
    EXPECT_EQ(fenced(src, merge_runs({{6, 7}, {1, 2}, {3, 3}}), "py", 10000, truncated),
              "```py\n1\t1\n2\t2\n3\t3\n... (gap) ...\n6\t6\n7\t7\n```\n");
    EXPECT_FALSE(truncated);
    const auto cut = fenced(src, {{1, 10}}, "py", 80, truncated);
    EXPECT_TRUE(truncated);
    EXPECT_LE(cut.size(), 80U);
    EXPECT_NE(cut.find("... (truncated: lines "), std::string::npos) << cut;
}

TEST(EngineMcpBudget, MergeRunsJoinsOverlapsAndOneLineHoles) {
    const auto runs = merge_runs({{10, 12}, {1, 3}, {5, 8}, {2, 4}, {20, 20}, {15, 16}});
    ASSERT_EQ(runs.size(), 3U);
    EXPECT_EQ(runs[0].first, 1U); // 1-4 and 5-8 touch; line 9 alone is a hole worth showing
    EXPECT_EQ(runs[0].last, 12U);
    EXPECT_EQ(runs[1].first, 15U); // two lines apart: a gap
    EXPECT_EQ(runs[1].last, 16U);
    EXPECT_EQ(runs[2].first, 20U);
}

TEST(EngineMcpBudget, TheBodyGivesWayAndNeverACallToMakeNext) {
    ulsp::render::Frame f;
    f.summary = "many";
    for (int i = 0; i < 1000; ++i) {
        f.body += "line " + std::to_string(i) + "\n";
    }
    f.next = {{"search", {{"cursor", "\"p20\""}}}, {"settle", {}}};
    f.cap = 2000;
    const auto cut = ulsp::render::render(f);
    EXPECT_LE(cut.size(), f.cap);
    EXPECT_NE(cut.find("[truncated: "), std::string::npos) << cut;
    EXPECT_TRUE(cut.ends_with("\nnext: search {\"cursor\":\"p20\"}\nnext: settle {}\n")) << cut;

    // Half a call is no call.
    f.next.insert(f.next.begin(), {"explore", {{"query", '"' + std::string(5000, 'q') + '"'}}});
    const auto without = ulsp::render::render(f);
    EXPECT_LE(without.size(), f.cap);
    EXPECT_EQ(without.find("qqq"), std::string::npos) << without;
    EXPECT_NE(without.find("\nnext: search "), std::string::npos) << without;
}

class EngineMcpBudgetLive : public ulsp::test::McpFixture {};

TEST_F(EngineMcpBudgetLive, ExploreNeverExceedsTheRequestedBudget) {
    start();
    for (const int budget : {2000, 2500, 4000, 13000, 24000}) {
        const auto r = call(
            "explore", R"({"query":"main parseConfig serve open_store log Store","budget_chars":)" +
                           std::to_string(budget) + "}");
        EXPECT_FALSE(r.is_error) << r.text;
        EXPECT_LE(r.text.size(), static_cast<std::size_t>(budget)) << budget;
    }
    // The schema's range is the range: a host inlines no more than 24000.
    for (const int budget : {1999, 24001}) {
        EXPECT_TRUE(
            call("explore", R"({"query":"main","budget_chars":)" + std::to_string(budget) + "}")
                .is_error)
            << budget;
    }
    const auto tight =
        call("explore",
             R"({"query":"main parseConfig serve open_store log Store","budget_chars":2000})");
    EXPECT_TRUE(tight.text.find("Not shown above") != std::string::npos ||
                tight.text.find("truncated") != std::string::npos)
        << tight.text;
}

TEST_F(EngineMcpBudgetLive, MaxFilesBoundsTheSourceBlocks) {
    start();
    const auto r =
        call("explore", R"({"query":"main parseConfig serve open_store log","max_files":1})");
    std::size_t headers = 0;
    for (std::size_t at = r.text.find("\n**`"); at != std::string::npos;
         at = r.text.find("\n**`", at + 1)) {
        ++headers;
    }
    EXPECT_EQ(headers, 1U) << r.text;
}

} // namespace
