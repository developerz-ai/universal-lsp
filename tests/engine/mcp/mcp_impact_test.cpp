// `limit` cuts the list of dependents and nothing else. The counts, the files, the tests
// and the risk are of the whole walk: "0 tests" from the part of it that was listed sends
// an agent to change what a test covers without running it. What it cuts is on the pages
// after.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using ulsp::test::spit;
using ulsp::test::ToolCall;

class EngineMcpImpact : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        // 30 callers in a file that sorts before the test, which is called last.
        spit(repo() / "big/core.py", "def target():\n    return 1\n");
        std::string callers = "from big.core import target\n";
        for (int i = 0; i < 30; ++i) {
            callers += "\n\ndef c" + std::to_string(100 + i) + "():\n    return target()\n";
        }
        spit(repo() / "big/callers.py", callers);
        spit(repo() / "tests/test_target.py", "from big.callers import c129\n\n\n"
                                              "def test_it():\n    assert c129() == 1\n");
        start();
    }
};

bool has(const ToolCall& answer, std::string_view text) {
    return answer.text.find(text) != std::string::npos;
}

TEST_F(EngineMcpImpact, TheLimitCutsTheListAndNothingElse) {
    const auto whole = call("impact", R"({"handles":["target"]})");
    const auto cut = call("impact", R"({"handles":["target"],"limit":5})");
    ASSERT_TRUE(has(whole, "tests (1):\n- tests/test_target.py")) << whole.text;
    EXPECT_TRUE(has(cut, "tests (1):\n- tests/test_target.py")) << cut.text;
    const auto risk = [](const ToolCall& answer) {
        const auto at = answer.text.find("\nrisk: ") + 1;
        return answer.text.substr(at, answer.text.find('\n', at) - at);
    };
    EXPECT_EQ(risk(cut), risk(whole));
    EXPECT_TRUE(has(cut, "(5 listed)")) << cut.text;
    EXPECT_FALSE(has(whole, " listed)")) << whole.text;
    EXPECT_TRUE(has(cut, " more\n")) << cut.text;
    EXPECT_FALSE(has(cut, "past depth")) << "the depth cut nothing\n" << cut.text;
}

// The next page goes on with the list. A smaller depth, which was offered before, leaves
// the direct dependents of a hub as many as they were.
TEST_F(EngineMcpImpact, WhatTheLimitCutIsOnTheNextPage) {
    const auto first = call("impact", R"({"handles":["target"],"limit":20})");
    const auto count = first.text.find("→ ") + std::string_view("→ ").size();
    const auto all = first.text.substr(count, first.text.find(" dependents") - count);
    EXPECT_TRUE(has(first, "(20 listed)")) << first.text;
    ASSERT_EQ(first.next().size(), 1U) << first.text;
    const auto rest = call("impact", first.next().front().arguments);
    EXPECT_TRUE(has(rest, all + " dependents")) << rest.text;
    EXPECT_TRUE(has(rest, "(21-" + all + " listed)")) << rest.text;
    EXPECT_FALSE(has(rest, "risk: ")) << "said on the first page\n" << rest.text;
    EXPECT_TRUE(rest.next().empty()) << rest.text;
}

TEST_F(EngineMcpImpact, TheDepthSaysThatMoreIsPastIt) {
    const auto near = call("impact", R"({"handles":["target"],"depth":1})");
    EXPECT_TRUE(has(near, "; more past depth 1")) << near.text;
    EXPECT_TRUE(has(near, "tests (0):")) << near.text;
}

} // namespace
