// What `ulsp/impact` says of tests: `tests` empty is "none found", and `testsKnown` what that is
// worth. A test that only may run the symbol is told apart, with the places that say so.
#include "lsp_navigation_fixture.hpp"

#include <gtest/gtest.h>

#include <cstdint>

namespace ulsp::test {
namespace {

class LspImpact : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "pkg/lone.py", "class Lone:\n    def _aid(self):\n        return 1\n\n\n"
                                     "class Other:\n    def _aid(self):\n        return 2\n\n\n"
                                     "def _spare():\n    return 1\n");
        spit(repo() / "tests/test_lone.py", "def test_lone(lone):\n    assert lone._aid()\n");
        spit(repo() / "tests/test_extra.py",
             "from pkg.lone import _extra\n\n\ndef test_e():\n    _extra()\n");
        spit(repo() / "shop/Shop.csproj", "<Project Sdk=\"Microsoft.NET.Sdk\"></Project>\n");
        spit(repo() / "shop/Till.cs", "namespace Shop;\npublic partial class Till {}\n");
        spit(repo() / "shop/Cash.cs", "namespace Shop;\npublic partial class Till {}\n");
        spit(repo() / "shop/Desk.cs", "namespace Shop;\npublic class Desk {\n"
                                      "  public object Make() { return new Till(); }\n}\n");
        LspNavigation::SetUp();
    }
};

TEST_F(LspImpact, OverLimitTestIsNamed) {
    const std::string path = "tests/test_over_limit.py";
    spit(repo() / path, std::string(9U << 10, '\n'));
    fs::resize_file(repo() / path, (std::uintmax_t{64} << 20) + 1); // which nobody searches
    const std::string possible_path = "tests/test_prefix.py";
    spit(repo() / possible_path,
         "def test_prefix():\n    assert _spare()\n" + std::string(4U << 20, '\n'));
    settle_index();
    const Reply r = request("ulsp/impact", R"({"symbol":"_spare"})");
    ASSERT_EQ(r.error(), 0) << r.message();
    const auto gaps = r.result().require("testFilesOverLimit").elements();
    ASSERT_EQ(gaps.size(), 1U) << dump(r);
    EXPECT_EQ(gaps.front().as_string(), path);
    const auto possible = r.result().require("possibleTests").elements();
    ASSERT_EQ(possible.size(), 1U) << dump(r);
    EXPECT_EQ(possible.front().require("path").as_string(), possible_path);
    EXPECT_EQ(possible.front().require("why").as_string(), "bounded_prefix");
    EXPECT_TRUE(possible.front().require("lines").elements().empty());
    EXPECT_TRUE(r.result().require("tests").elements().empty());
    EXPECT_FALSE(r.result().require("testWalkCut").as_bool());
}

// Lines are 0-based, as those of `items` are.
TEST_F(LspImpact, PossibleTestsAreToldApart) {
    const Reply r = request("ulsp/impact", R"({"symbol":"Lone._aid"})");
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_TRUE(r.result().require("tests").elements().empty()) << dump(r);
    EXPECT_EQ(r.result().require("testsKnown").as_string(), "possible") << dump(r);
    const auto possible = r.result().require("possibleTests").elements();
    ASSERT_EQ(possible.size(), 1U) << dump(r);
    EXPECT_EQ(possible[0].require("path").as_string(), "tests/test_lone.py");
    EXPECT_EQ(possible[0].require("why").as_string(), "guessed_edge");
    const auto lines = possible[0].require("lines").elements();
    ASSERT_EQ(lines.size(), 1U) << dump(r);
    EXPECT_EQ(lines[0].as_uint32(), 1U);
    EXPECT_EQ(r.result().require("testFilesUnread").as_uint32(), 0U);
    EXPECT_EQ(r.result().require("testNamesNotChecked").as_uint32(), 0U);
    EXPECT_FALSE(r.result().require("testWalkCut").as_bool());
}

// `new Till()` can mean either part of the class: a line of one of them is a change of it.
TEST_F(LspImpact, ALineOfAPartialClassIsAChangeOfTheClass) {
    const Reply r =
        request("ulsp/impact", R"({"diff":"--- a/shop/Till.cs\n+++ b/shop/Till.cs\n@@ -2 +2 @@\n)"
                               R"(-class Till {}\n+public partial class Till {}\n"})");
    ASSERT_EQ(r.error(), 0) << r.message();
    const auto items = r.result().require("items").elements();
    ASSERT_EQ(items.size(), 1U) << dump(r);
    EXPECT_TRUE(items[0].require("name").as_string().ends_with("Desk.Make")) << dump(r);
}

// Of lines that the file does not have nobody knows which definition they are.
TEST_F(LspImpact, AFileThatADiffDoesNotFitChangesWholeAndIsNamed) {
    const Reply r =
        request("ulsp/impact", R"({"diff":"--- a/pkg/lone.py\n+++ b/pkg/lone.py\n@@ -3 +3 @@\n)"
                               R"(-        return 7\n+        return 8\n"})");
    ASSERT_EQ(r.error(), 0) << r.message();
    const auto whole = r.result().field("takenWhole");
    ASSERT_TRUE(whole.present()) << dump(r);
    ASSERT_EQ(whole.elements().size(), 1U) << dump(r);
    EXPECT_EQ(whole.elements()[0].as_string(), "pkg/lone.py");
    EXPECT_EQ(r.result().require("seeds").as_uint32(), 6U)
        << "the file, Lone, Other, the two _aid and _spare: " << dump(r);
}

// `_spare` was `_extra` before the diff, and nothing of the index says so.
TEST_F(LspImpact, WhatADiffTakesAwayIsNamedWithWhoStillWritesIt) {
    const Reply r = request("ulsp/impact",
                            R"({"diff":"--- a/pkg/lone.py\n+++ b/pkg/lone.py\n@@ -11,2 +11,2 @@\n)"
                            R"(-def _extra():\n+def _spare():\n     return 1\n"})");
    ASSERT_EQ(r.error(), 0) << r.message();
    const auto gone = r.result().field("gone");
    ASSERT_TRUE(gone.present()) << dump(r);
    ASSERT_EQ(gone.elements().size(), 1U) << dump(r);
    EXPECT_EQ(gone.elements()[0].require("name").as_string(), "_extra");
    EXPECT_EQ(gone.elements()[0].require("line").as_uint32(), 10U);
    const auto uses = gone.elements()[0].require("uses").elements();
    ASSERT_EQ(uses.size(), 2U) << dump(r);
    EXPECT_TRUE(uses[1].require("uri").as_string().ends_with("tests/test_extra.py")) << dump(r);
    EXPECT_EQ(uses[1].require("line").as_uint32(), 4U);
    const auto possible = r.result().require("possibleTests").elements();
    ASSERT_EQ(possible.size(), 1U) << dump(r);
    EXPECT_EQ(possible[0].require("why").as_string(), "unexplained_use");
    EXPECT_EQ(r.result().require("goneUnread").as_uint32(), 0U);
    const auto cut = r.result().field("goneCut");
    ASSERT_TRUE(cut.present()) << dump(r);
    EXPECT_FALSE(cut.as_bool()) << "there was time for every file";
}

TEST_F(LspImpact, NoTestFoundIsUnknown) {
    const Reply r = request("ulsp/impact", R"({"symbol":"_spare"})");
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_TRUE(r.result().require("tests").elements().empty()) << dump(r);
    EXPECT_TRUE(r.result().require("possibleTests").elements().empty()) << dump(r);
    EXPECT_EQ(r.result().require("testsKnown").as_string(), "unknown") << dump(r);
}

} // namespace
} // namespace ulsp::test
