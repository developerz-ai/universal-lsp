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

TEST(EngineMcpBudget, TheBlastRadiusKeepsItsFirstLineAndCountsTheRest) {
    using ulsp::mcp::detail::fit_blast;
    const std::string head = "**Blast radius**\n\n- `a` (a.py:1) — 1 caller\n";
    const std::string rest = "- `b` (b.py:1) — 1 caller\n- `c` (c.py:1) — 1 caller\n";
    EXPECT_EQ(fit_blast(head + rest, 1000), head + rest);
    EXPECT_EQ(fit_blast(head + rest, 0), head + "- +2 more\n");
    EXPECT_EQ(fit_blast(head + rest, head.size() + rest.size() - 1),
              head + rest.substr(0, rest.size() / 2) + "- +1 more\n");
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

TEST_F(EngineMcpBudgetLive, RelationPagesKeepOrderLocationsAndProvenance) {
    ulsp::test::spit(repo() / "pkg/paged.py",
                     "class Alpha:\n    def fetch(self):\n        return 1\n\n"
                     "class Beta:\n    def fetch(self):\n        return 2\n\n"
                     "def first():\n    return Alpha().fetch()\n\n"
                     "def second():\n    return Alpha().fetch()\n\n"
                     "def maybe(x):\n    return x.fetch()\n");
    start();
    const auto whole = call("relations", R"({"handle":"Alpha.fetch","allow_heuristic":true})");
    auto page = call("relations", R"({"handle":"Alpha.fetch","allow_heuristic":true,"limit":1})");
    std::size_t previous = 0;
    int line = 10;
    const auto rows = {"function first", "function second", "function maybe"};
    for (const std::string row : rows) {
        ASSERT_FALSE(page.is_error) << page.text;
        EXPECT_NE(page.text.find("3 callers within 1 hop (2 certain, 1 uncertain)"),
                  std::string::npos)
            << page.text;
        const auto at = page.text.find(row);
        ASSERT_NE(at, std::string::npos) << page.text;
        for (const std::string_view other : rows) {
            if (other != row) {
                EXPECT_EQ(page.text.find(other), std::string::npos) << page.text;
            }
        }
        const auto end = page.text.find('\n', at);
        const auto evidence = page.text.substr(at, end - at);
        EXPECT_TRUE(evidence.ends_with("  at line " + std::to_string(line))) << evidence;
        if (row == "function maybe") {
            EXPECT_NE(evidence.find("(candidate 1 of 2)"), std::string::npos) << evidence;
        }
        const auto ordered = whole.text.find(row);
        ASSERT_NE(ordered, std::string::npos) << whole.text;
        EXPECT_LT(previous, ordered) << whole.text;
        const auto handle = evidence.find(" #");
        ASSERT_NE(handle, std::string::npos) << evidence;
        EXPECT_TRUE(whole.text.substr(ordered, whole.text.find('\n', ordered) - ordered)
                        .ends_with(evidence.substr(handle)))
            << whole.text;
        previous = ordered;
        std::string cursor;
        for (const auto& next : page.next()) {
            if (next.tool == "relations" &&
                next.arguments.find("\"cursor\"") != std::string::npos) {
                cursor = next.arguments;
            }
        }
        if (line == 16) {
            EXPECT_TRUE(cursor.empty()) << page.text;
        } else {
            ASSERT_FALSE(cursor.empty()) << page.text;
            EXPECT_NE(page.text.find("... " + std::to_string((16 - line) / 3) + " more\n"),
                      std::string::npos)
                << page.text;
            page = call("relations", cursor);
        }
        line += 3;
    }
    const auto path = whole.text.find("\npkg/paged.py\n");
    ASSERT_NE(path, std::string::npos) << whole.text;
    EXPECT_NE(whole.text.find("function first (pkg/paged.py:9)"), std::string::npos) << whole.text;
    EXPECT_EQ(whole.text.find("function second (pkg/paged.py:"), std::string::npos) << whole.text;
}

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

TEST_F(EngineMcpBudgetLive, GroupedRelationsKeepCountsAndDoNotRenderPastTheEnd) {
    std::string code;
    for (const char* name : {"A", "B", "C", "D", "E"}) {
        code += "class " + std::string(name) + ":\n    def fetch(self):\n        return 1\n\n\n";
    }
    code += "def sure():\n    return 1\n\n\ndef pick(x):\n    return x.fetch() + sure()\n";
    ulsp::test::spit(repo() / "pkg/grouped.py", code);
    start();
    const std::string args =
        R"({"handle":"pick","direction":"callees","allow_heuristic":true,"limit":1)";
    const auto first = call("relations", args + "}");
    ASSERT_FALSE(first.is_error) << first.text;
    const std::string_view count = "6 callees within 1 hop (1 certain, 5 uncertain)";
    EXPECT_NE(first.text.find(count), std::string::npos) << first.text;
    const std::string_view sure = "function sure (pkg/grouped.py:26)";
    EXPECT_NE(first.text.find(sure), std::string::npos) << first.text;
    EXPECT_NE(first.text.find("  at line 31 of the subject\n"), std::string::npos) << first.text;
    EXPECT_NE(first.text.find("... 1 more\n"), std::string::npos) << first.text;
    EXPECT_EQ(first.text.find("(candidate "), std::string::npos) << first.text;
    const auto next = first.next();
    ASSERT_EQ(next.size(), 2U) << first.text;
    ASSERT_EQ(next.front().tool, "relations") << first.text;
    const auto grouped = call("relations", next.front().arguments);
    ASSERT_FALSE(grouped.is_error) << grouped.text;
    EXPECT_NE(grouped.text.find(count), std::string::npos) << grouped.text;
    const std::string_view guess = "method fetch: 5 definitions, pkg/grouped.py:2 #";
    EXPECT_NE(grouped.text.find(guess), std::string::npos) << grouped.text;
    EXPECT_NE(grouped.text.find("(candidate 1 of 5)"), std::string::npos) << grouped.text;
    EXPECT_EQ(grouped.text.find("function sure"), std::string::npos) << grouped.text;
    for (const std::string cursor : {"p2", "p99"}) {
        const auto end = call("relations", args + R"(,"cursor":")" + cursor + R"("})");
        ASSERT_FALSE(end.is_error) << end.text;
        EXPECT_NE(end.text.find(count), std::string::npos) << end.text;
        EXPECT_EQ(end.text.find("function sure"), std::string::npos) << end.text;
        EXPECT_EQ(end.text.find("(candidate "), std::string::npos) << end.text;
        EXPECT_EQ(end.text.find("\"cursor\""), std::string::npos) << end.text;
    }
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
    EXPECT_NE(r.text.find("**Not shown above"), std::string::npos) << r.text;
}

TEST_F(EngineMcpBudgetLive, ExploreSaysTheMatchCountOnceAndKeepsSourceAndUseEvidence) {
    start();
    const auto answer = call("explore", R"({"query":"open_store"})");
    ASSERT_FALSE(answer.is_error) << answer.text;
    EXPECT_NE(answer.text.find(" symbols across "), std::string::npos) << answer.text;
    EXPECT_EQ(answer.text.find(" symbols across ", answer.text.find("\nindex:")), std::string::npos)
        << answer.text;
    EXPECT_NE(answer.text.find("**Uses of `open_store`**"), std::string::npos) << answer.text;
    EXPECT_NE(answer.text.find("pkg/service.py:5 in `serve`"), std::string::npos) << answer.text;
    EXPECT_NE(answer.text.find("- `open_store` (pkg/store.py:6) — 1 caller in `pkg/service.py`"),
              std::string::npos)
        << answer.text;
    EXPECT_NE(answer.text.find("**Source Code**\n\n**`pkg/store.py`**"), std::string::npos)
        << answer.text;
    EXPECT_NE(answer.text.find("; unexplained: none found"), std::string::npos) << answer.text;
    EXPECT_NE(answer.text.find("6\tdef open_store():"), std::string::npos) << answer.text;
    const auto dedup = call("explore", R"({"query":"open_store","dedup":true})");
    EXPECT_EQ(dedup.text.find("6\tdef open_store():"), std::string::npos) << dedup.text;
    EXPECT_NE(dedup.text.find("source sent earlier"), std::string::npos) << dedup.text;
    EXPECT_NE(dedup.text.find("pkg/service.py:5 in `serve`"), std::string::npos) << dedup.text;
}

} // namespace
