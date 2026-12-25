// What `ulsp/impact` says of tests: `tests` empty is "none found", and `testsKnown` what that is
// worth. A test that only may run the symbol is told apart, with the places that say so.
#include "lsp_navigation_fixture.hpp"

#include <gtest/gtest.h>

namespace ulsp::test {
namespace {

class LspImpact : public LspNavigation {
protected:
    void SetUp() override {
        spit(repo() / "pkg/lone.py", "class Lone:\n    def _aid(self):\n        return 1\n\n\n"
                                     "class Other:\n    def _aid(self):\n        return 2\n\n\n"
                                     "def _spare():\n    return 1\n");
        spit(repo() / "tests/test_lone.py", "def test_lone(lone):\n    assert lone._aid()\n");
        LspNavigation::SetUp();
    }
};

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

TEST_F(LspImpact, NoTestFoundIsUnknown) {
    const Reply r = request("ulsp/impact", R"({"symbol":"_spare"})");
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_TRUE(r.result().require("tests").elements().empty()) << dump(r);
    EXPECT_TRUE(r.result().require("possibleTests").elements().empty()) << dump(r);
    EXPECT_EQ(r.result().require("testsKnown").as_string(), "unknown") << dump(r);
}

} // namespace
} // namespace ulsp::test
